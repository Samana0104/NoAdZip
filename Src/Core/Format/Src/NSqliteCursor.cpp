#include "NSqliteCursor.h"

#include <QtEndian>

#include "NArchiveError.h"
#include "NByteParser.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 FIRST_PAGE_HEADER = 100;
constexpr size_t MAX_DEPTH = 40;
constexpr quint64 MAX_ROW_SIZE = 1000000000; // the limit of SQLite

constexpr quint8 INDEX_INNER = 2;
constexpr quint8 TABLE_INNER = 5;
constexpr quint8 INDEX_LEAF = 10;
constexpr quint8 TABLE_LEAF = 13;

// 7 bits in each byte, and 8 in the ninth one
quint64 ReadVarint(NByteParser& bytes)
{
    constexpr int LAST = 8;
    quint64 value = 0;
    for(int index = 0; index <= LAST; index++)
    {
        const quint8 byte = bytes.ReadU8();
        if(index == LAST)
        {
            value = value << 8 | byte;
            break;
        }
        value = value << 7 | (byte & 0x7F);
        if(!(byte & 0x80))
        {
            break;
        }
    }
    return value;
}

qint64 ReadInteger(NByteParser& bytes, int size)
{
    quint64 value = 0;
    for(int index = 0; index < size; index++)
    {
        value = value << 8 | bytes.ReadU8();
    }
    const int unused = 64 - size * 8;
    return static_cast<qint64>(value << unused) >> unused;
}

}

NSqliteCursor::NSqliteCursor(NSqliteFilePtr file, quint32 rootPage, bool hasRowId)
    : file(std::move(file))
    , hasRowId(hasRowId)
    , pagesLeft(this->file->GetPageCount())
{
    Enter(rootPage);
}

QByteArray NSqliteCursor::ReadPage(quint32 number)
{
    if(this->pagesLeft == 0)
    {
        ThrowDamaged();
    }
    this->pagesLeft--;
    const QByteArray page = this->file->ReadPage(number);
    return page;
}

void NSqliteCursor::Enter(quint32 number)
{
    if(this->nodes.size() >= MAX_DEPTH)
    {
        ThrowDamaged();
    }
    NNode node;
    node.page = ReadPage(number);
    node.header = number == 1 ? FIRST_PAGE_HEADER : 0;
    NByteParser header(node.page);
    header.Seek(node.header);
    const quint8 kind = header.ReadU8();
    header.Skip(2);
    node.cellCount = header.ReadBe16();
    node.isLeaf = kind == (this->hasRowId ? TABLE_LEAF : INDEX_LEAF);
    if(!node.isLeaf && kind != (this->hasRowId ? TABLE_INNER : INDEX_INNER))
    {
        ThrowDamaged();
    }
    this->nodes.push_back(std::move(node));
}

quint32 NSqliteCursor::GetCell(const NNode& node, quint32 index)
{
    NByteParser cells(node.page);
    cells.Seek(node.header + (node.isLeaf ? 8 : 12) + quint64{ index } * 2);
    const quint32 position = cells.ReadBe16();
    return position;
}

bool NSqliteCursor::Next(NSqliteRow& row)
{
    while(!this->nodes.empty())
    {
        NNode& node = this->nodes.back();
        const quint32 step = node.step++;
        if(node.isLeaf)
        {
            if(step < node.cellCount)
            {
                ReadRow(node.page, GetCell(node, step), row);
                return true;
            }
            this->nodes.pop_back();
            continue;
        }

        // child 0, row 0, child 1, row 1, ..., last child. Inner nodes of a table have no rows.
        const quint32 index = step / 2;
        const bool isRow = step % 2 != 0;
        if(index > node.cellCount || (isRow && index == node.cellCount))
        {
            this->nodes.pop_back();
        }
        else if(!isRow)
        {
            NByteParser bytes(node.page);
            bytes.Seek(index == node.cellCount ? node.header + 8 : GetCell(node, index));
            Enter(bytes.ReadBe32());
        }
        else if(!this->hasRowId)
        {
            ReadRow(node.page, GetCell(node, index) + sizeof(quint32), row);
            return true;
        }
    }
    return false;
}

void NSqliteCursor::ReadRow(const QByteArray& page, quint32 position, NSqliteRow& row)
{
    NByteParser cell(page);
    cell.Seek(position);
    const quint64 size = ReadVarint(cell);
    row.id = this->hasRowId ? static_cast<qint64>(ReadVarint(cell)) : 0;
    ReadValues(ReadPayload(page, cell.GetPos(), size), row);
}

QByteArray NSqliteCursor::ReadPayload(const QByteArray& page, quint64 position, quint64 size)
{
    // These numbers are a part of the format.
    const quint64 usable = this->file->GetUsableSize();
    const quint64 maxLocal = this->hasRowId ? usable - 35 : (usable - 12) * 64 / 255 - 23;
    const quint64 minLocal = (usable - 12) * 32 / 255 - 23;
    const quint64 chunkSize = usable - sizeof(quint32);
    if(size > MAX_ROW_SIZE)
    {
        ThrowDamaged();
    }
    quint64 local = size;
    if(size > maxLocal)
    {
        local = minLocal + (size - minLocal) % chunkSize;
        local = local > maxLocal ? minLocal : local;
    }

    NByteParser cell(page);
    cell.Seek(position);
    QByteArray payload = cell.ReadBytes(local);
    // The rest is in a chain of pages.
    quint32 next = local < size ? cell.ReadBe32() : 0;
    while(static_cast<quint64>(payload.size()) < size)
    {
        NByteParser chunk(ReadPage(next));
        next = chunk.ReadBe32();
        payload += chunk.ReadBytes(std::min(chunkSize, size - static_cast<quint64>(payload.size())));
    }
    return payload;
}

void NSqliteCursor::ReadValues(const QByteArray& payload, NSqliteRow& row) const
{
    constexpr std::array<int, 7> INTEGER_SIZES{ 0, 1, 2, 3, 4, 6, 8 };
    constexpr quint64 REAL_TYPE = 7;
    constexpr quint64 ZERO_TYPE = 8;
    constexpr quint64 ONE_TYPE = 9;
    constexpr quint64 FIRST_BYTES_TYPE = 12;
    row.values.clear();
    NByteParser types(payload);
    const quint64 typesEnd = ReadVarint(types);
    NByteParser data(payload);
    data.Seek(typesEnd);
    while(types.GetPos() < typesEnd)
    {
        const quint64 type = ReadVarint(types);
        NSqliteValue value;
        if(type >= FIRST_BYTES_TYPE)
        {
            const bool isText = type % 2 != 0;
            value.kind = isText ? NSqliteKind::TEXT : NSqliteKind::BLOB;
            value.bytes = data.ReadBytes((type - FIRST_BYTES_TYPE) / 2);
            if(isText)
            {
                value.bytes = this->file->ToUtf8(value.bytes);
            }
        }
        else if(type == REAL_TYPE)
        {
            value.kind = NSqliteKind::REAL;
            value.real = std::bit_cast<double>(data.ReadBe64());
        }
        else if(type == ZERO_TYPE || type == ONE_TYPE)
        {
            value.kind = NSqliteKind::INTEGER;
            value.integer = type == ONE_TYPE ? 1 : 0;
        }
        else if(type > ONE_TYPE)
        {
            ThrowDamaged();
        }
        else if(type > 0)
        {
            value.kind = NSqliteKind::INTEGER;
            value.integer = ReadInteger(data, INTEGER_SIZES[static_cast<size_t>(type)]);
        }
        row.values.push_back(std::move(value));
    }
}

}
