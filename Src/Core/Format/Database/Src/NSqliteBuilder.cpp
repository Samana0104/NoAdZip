#include "NSqliteBuilder.h"

#include "NArchiveError.h"
#include "NPackField.h"

namespace NoAdZip
{

NSqliteBuilder::NSqliteBuilder(NFileWriter& out)
    : out(out)
{
    out.Write(std::vector<quint8>(PAGE_BYTES));
}

QByteArray NSqliteBuilder::ToVarint(quint64 value)
{
    constexpr quint64 LARGE = 1ULL << 56; // needs all 8 bits of the ninth byte
    constexpr quint8 MORE = 0x80;
    QByteArray bytes;
    if(value >= LARGE)
    {
        bytes.prepend(static_cast<char>(value));
        value >>= 8;
        for(int index = 0; index < 8; index++)
        {
            bytes.prepend(static_cast<char>((value & 0x7F) | MORE));
            value >>= 7;
        }
    }
    else
    {
        bytes.prepend(static_cast<char>(value & 0x7F));
        value >>= 7;
        while(value > 0)
        {
            bytes.prepend(static_cast<char>((value & 0x7F) | MORE));
            value >>= 7;
        }
    }
    return bytes;
}

void NSqliteBuilder::NRecord::AddNull()
{
    this->kinds += ToVarint(0);
}

void NSqliteBuilder::NRecord::AddInteger(qint64 value)
{
    // The kinds 1 to 6 stand for these sizes, and 8 and 9 for 0 and 1.
    constexpr std::array<int, 6> SIZES{ 1, 2, 3, 4, 6, 8 };
    constexpr quint64 KIND_ZERO = 8;
    if(value == 0 || value == 1)
    {
        this->kinds += ToVarint(KIND_ZERO + static_cast<quint64>(value));
        return;
    }
    const int bits = static_cast<int>(std::bit_width(static_cast<quint64>(value < 0 ? ~value : value))) + 1;
    const auto size = std::ranges::find_if(SIZES, [bits](int bytes)
                                           {
                                               return bytes * 8 >= bits;
                                           });
    this->kinds += ToVarint(static_cast<quint64>(size - SIZES.begin()) + 1);
    for(int index = *size - 1; index >= 0; index--)
    {
        this->values += static_cast<char>(value >> (index * 8));
    }
}

void NSqliteBuilder::NRecord::AddReal(double value)
{
    constexpr quint64 KIND_REAL = 7;
    this->kinds += ToVarint(KIND_REAL);
    QByteArray bytes(sizeof(quint64), Qt::Uninitialized);
    qToBigEndian(std::bit_cast<quint64>(value), bytes.data());
    this->values += bytes;
}

void NSqliteBuilder::NRecord::AddText(const QByteArray& text)
{
    constexpr quint64 FIRST_KIND = 13;
    this->kinds += ToVarint(FIRST_KIND + static_cast<quint64>(text.size()) * 2);
    this->values += text;
}

void NSqliteBuilder::NRecord::AddBlob(const QByteArray& data)
{
    constexpr quint64 FIRST_KIND = 12;
    this->kinds += ToVarint(FIRST_KIND + static_cast<quint64>(data.size()) * 2);
    this->values += data;
}

QByteArray NSqliteBuilder::NRecord::GetBytes() const
{
    // The size at the start counts itself.
    QByteArray size = ToVarint(static_cast<quint64>(this->kinds.size()) + 1);
    size = ToVarint(static_cast<quint64>(this->kinds.size() + size.size()));
    return size + this->kinds + this->values;
}

quint32 NSqliteBuilder::AddPage(const std::vector<quint8>& data)
{
    if(this->pageCount == std::numeric_limits<quint32>::max() - 1)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    this->out.Write(data);
    this->pageCount++;
    return this->pageCount;
}

QByteArray NSqliteBuilder::MakeCell(const QByteArray& record, quint64 row)
{
    // These limits are part of the format.
    constexpr qsizetype MAX_LOCAL = PAGE_BYTES - 35;
    constexpr qsizetype MIN_LOCAL = (PAGE_BYTES - 12) * 32 / 255 - 23;
    constexpr qsizetype OVERFLOW_SIZE = PAGE_BYTES - sizeof(quint32);
    QByteArray cell = ToVarint(static_cast<quint64>(record.size())) + ToVarint(row);
    if(record.size() <= MAX_LOCAL)
    {
        return cell + record;
    }
    const qsizetype wanted = MIN_LOCAL + (record.size() - MIN_LOCAL) % OVERFLOW_SIZE;
    const qsizetype local = wanted <= MAX_LOCAL ? wanted : MIN_LOCAL;
    NByteBuilder place;
    place.AddBe(this->pageCount + 1);
    cell += record.first(local);
    cell += QByteArray(place.GetBytes());
    for(qsizetype pos = local; pos < record.size(); pos += OVERFLOW_SIZE)
    {
        const QByteArray part = record.mid(pos, OVERFLOW_SIZE);
        const bool isLast = pos + OVERFLOW_SIZE >= record.size();
        NByteBuilder page;
        page.AddBe(isLast ? quint32{ 0 } : this->pageCount + 2);
        page.AddBytes(part);
        page.Pad(PAGE_BYTES);
        static_cast<void>(AddPage(page.GetBytes()));
    }
    return cell;
}

std::vector<quint8> NSqliteBuilder::MakePage(const NPage& page, std::optional<quint32> rightChild, size_t start)
{
    constexpr quint8 KIND_LEAF = 0x0D;
    constexpr quint8 KIND_BRANCH = 0x05;
    std::vector<quint8> bytes(PAGE_BYTES);
    size_t content = PAGE_BYTES;
    NByteBuilder places;
    for(const QByteArray& cell : page.cells)
    {
        content -= static_cast<size_t>(cell.size());
        std::memcpy(bytes.data() + content, cell.constData(), static_cast<size_t>(cell.size()));
        places.AddBe(static_cast<quint16>(content));
    }
    NByteBuilder header;
    header.AddU8(rightChild ? KIND_BRANCH : KIND_LEAF);
    header.AddBe(quint16{ 0 });
    header.AddBe(static_cast<quint16>(page.cells.size()));
    header.AddBe(static_cast<quint16>(content));
    header.AddU8(0);
    if(rightChild)
    {
        header.AddBe(*rightChild);
    }
    header.AddBytes(places.GetBytes());
    std::ranges::copy(header.GetBytes(), bytes.begin() + static_cast<ptrdiff_t>(start));
    return bytes;
}

void NSqliteBuilder::FinishLeaf()
{
    const quint32 page = AddPage(MakePage(this->leaf, std::nullopt, 0));
    this->children.push_back({ page, this->rowCount });
    this->leaf = NPage();
}

void NSqliteBuilder::AddRow(const NRecord& record)
{
    const QByteArray cell = MakeCell(record.GetBytes(), this->rowCount + 1);
    const size_t cellSize = static_cast<size_t>(cell.size()) + sizeof(quint16);
    if(this->leaf.size + cellSize > this->leafRoom)
    {
        FinishLeaf();
    }
    this->leaf.cells.push_back(cell);
    this->leaf.size += cellSize;
    this->rowCount++;
}

std::vector<quint8> NSqliteBuilder::MakeBranch(std::span<const NChild> group, size_t start)
{
    NPage page;
    for(const NChild& child : group.first(group.size() - 1))
    {
        NByteBuilder place;
        place.AddBe(child.page);
        page.cells.push_back(QByteArray(place.GetBytes()) + ToVarint(child.lastRow));
    }
    // The last child has its place in the header.
    std::vector<quint8> bytes = MakePage(page, group.back().page, start);
    return bytes;
}

std::vector<quint8> NSqliteBuilder::MakeRoot(size_t start)
{
    constexpr size_t MAX_CELL_SIZE = sizeof(quint32) + 9 + sizeof(quint16); // with its place
    if(this->children.empty())
    {
        std::vector<quint8> page = MakePage(this->leaf, std::nullopt, start);
        return page;
    }
    FinishLeaf();
    const size_t capacity = (PAGE_BYTES - BRANCH_HEADER_SIZE - start) / MAX_CELL_SIZE + 1;
    while(this->children.size() > capacity)
    {
        // Groups of about the same size, because a group needs more than one child.
        const std::span<const NChild> all(this->children);
        const size_t groupCount = (all.size() + capacity - 1) / capacity;
        std::vector<NChild> parents;
        for(size_t index = 0; index < groupCount; index++)
        {
            const size_t first = all.size() * index / groupCount;
            const size_t end = all.size() * (index + 1) / groupCount;
            parents.push_back({ AddPage(MakeBranch(all.subspan(first, end - first), 0)), all[end - 1].lastRow });
        }
        this->children = std::move(parents);
    }
    std::vector<quint8> root = MakeBranch(this->children, start);
    return root;
}

void NSqliteBuilder::FinishTable(const QByteArray& name, const QByteArray& statement)
{
    const quint32 root = AddPage(MakeRoot(0));
    NRecord record;
    record.AddText(QByteArrayLiteral("table"));
    record.AddText(name);
    record.AddText(name);
    record.AddInteger(root);
    record.AddText(statement);
    this->schema.push_back(std::move(record));
    this->leaf = NPage();
    this->children.clear();
    this->rowCount = 0;
}

void NSqliteBuilder::Finish()
{
    constexpr quint8 MAX_SHARE = 64;
    constexpr quint8 MIN_SHARE = 32;
    constexpr quint32 SCHEMA_FORMAT = 4;
    constexpr quint32 ENCODING_UTF8 = 1;
    constexpr quint32 SQLITE_VERSION = 3045000;
    constexpr size_t RESERVED_SIZE = 20;
    this->leafRoom -= FILE_HEADER_SIZE; // One of the leaves may be on the first page.
    for(const NRecord& record : this->schema)
    {
        AddRow(record);
    }
    std::vector<quint8> first = MakeRoot(FILE_HEADER_SIZE);
    NByteBuilder header;
    header.AddBytes(QByteArrayLiteral("SQLite format 3\0"));
    header.AddBe(static_cast<quint16>(PAGE_BYTES));
    header.AddU8(1); // no log for writing and reading
    header.AddU8(1);
    header.AddU8(0); // nothing reserved
    header.AddU8(MAX_SHARE);
    header.AddU8(MIN_SHARE);
    header.AddU8(MIN_SHARE);
    header.AddBe(quint32{ 1 }); // changes
    header.AddBe(this->pageCount);
    header.AddBe(quint64{ 0 }); // no free pages
    header.AddBe(quint32{ 1 }); // changes of the tables
    header.AddBe(SCHEMA_FORMAT);
    header.AddBe(quint64{ 0 });
    header.AddBe(ENCODING_UTF8);
    header.AddBytes(QByteArray(static_cast<qsizetype>(sizeof(quint32) * 3 + RESERVED_SIZE), '\0'));
    header.AddBe(quint32{ 1 });
    header.AddBe(SQLITE_VERSION);
    std::ranges::copy(header.GetBytes(), first.begin());
    this->out.WriteAt(0, first);
}

}
