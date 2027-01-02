#include "NMobiIndex.h"

#include "NArchiveError.h"
#include "NByteParser.h"

namespace NoAdZip
{

namespace
{

// 7 bits in each byte. The last byte has the top bit.
quint32 ReadNumber(const QByteArrayView data, qsizetype& pos)
{
    constexpr quint8 IS_LAST = 0x80;
    constexpr int MAX_BYTES = 5;
    quint32 number = 0;
    for(int count = 0; count < MAX_BYTES; count++)
    {
        if(pos >= data.size())
        {
            ThrowDamaged();
        }
        const quint8 byte = static_cast<quint8>(data[pos]);
        pos++;
        number = number << 7 | (byte & 0x7F);
        if((byte & IS_LAST) != 0)
        {
            return number;
        }
    }
    ThrowDamaged();
}

}

std::optional<quint32> NMobiIndex::NEntry::Get(const quint8 tag, const size_t number) const
{
    const auto found = this->values.find(tag);
    const std::optional<quint32> value = found != this->values.end() && number < found->second.size() ? std::optional(found->second[number]) : std::nullopt;
    return value;
}

NMobiIndex::NMobiIndex(const NPalmDatabase& database, const size_t record)
{
    constexpr quint64 COUNT_POS = 24;
    constexpr quint64 LABELS_POS = 52;
    const QByteArray head = database.Read(record);
    if(!head.startsWith("INDX"))
    {
        ThrowDamaged();
    }
    NByteParser parser(head);
    parser.Seek(COUNT_POS);
    const quint32 recordCount = parser.ReadBe32();
    parser.Seek(LABELS_POS);
    const quint32 labelCount = parser.ReadBe32();
    const size_t available = database.GetRecords().size() - record - 1;
    if(recordCount > available || labelCount > available - recordCount)
    {
        ThrowDamaged();
    }
    ReadTags(head);
    for(quint32 index = 0; index < recordCount; index++)
    {
        ReadRecord(database.Read(record + 1 + index));
    }
    for(quint32 index = 0; index < labelCount; index++)
    {
        this->labels.push_back(database.Read(record + 1 + recordCount + index));
    }
}

const std::vector<NMobiIndex::NEntry>& NMobiIndex::GetEntries() const
{
    return this->entries;
}

QByteArray NMobiIndex::GetLabel(const quint32 offset) const
{
    constexpr quint32 RECORD_BITS = 16;
    QByteArray label;
    const size_t record = offset >> RECORD_BITS;
    if(record < this->labels.size())
    {
        const QByteArrayView data = this->labels[record];
        qsizetype pos = offset & ((1U << RECORD_BITS) - 1);
        const quint32 size = ReadNumber(data, pos);
        if(size > data.size() - pos)
        {
            ThrowDamaged();
        }
        label = data.sliced(pos, size).toByteArray();
    }
    return label;
}

void NMobiIndex::ReadTags(const QByteArray& record)
{
    constexpr quint64 SIZE_POS = 4;
    constexpr quint32 TAG_SIZE = 4;
    constexpr quint32 MAX_FLAGS = 64;
    NByteParser parser(record);
    parser.Seek(SIZE_POS);
    parser.Seek(parser.ReadBe32());
    const quint64 start = parser.GetPos();
    if(parser.ReadBytes(TAG_SIZE) != "TAGX")
    {
        ThrowDamaged();
    }
    const quint32 size = parser.ReadBe32();
    this->flagCount = parser.ReadBe32();
    if(this->flagCount > MAX_FLAGS)
    {
        ThrowDamaged();
    }
    while(parser.GetPos() + TAG_SIZE <= start + size)
    {
        NTag tag;
        tag.tag = parser.ReadU8();
        tag.valueCount = parser.ReadU8();
        tag.mask = parser.ReadU8();
        tag.isEnd = parser.ReadU8() != 0;
        this->tags.push_back(tag);
    }
}

void NMobiIndex::ReadRecord(const QByteArray& record)
{
    constexpr quint64 LIST_POS = 20;
    constexpr quint64 MAGIC_SIZE = 4;
    constexpr size_t MAX_ENTRIES = 4'000'000;
    NByteParser parser(record);
    parser.Seek(LIST_POS);
    const quint32 listPos = parser.ReadBe32();
    const quint32 count = parser.ReadBe32();
    parser.Seek(listPos + MAGIC_SIZE);
    if(count > parser.GetLeft() / sizeof(quint16) || this->entries.size() + count > MAX_ENTRIES)
    {
        ThrowDamaged();
    }
    std::vector<qsizetype> starts;
    for(quint32 index = 0; index < count; index++)
    {
        starts.push_back(parser.ReadBe16());
    }
    starts.push_back(listPos);
    const QByteArrayView data(record);
    for(quint32 index = 0; index < count; index++)
    {
        const qsizetype start = starts[index];
        const qsizetype end = starts[index + 1];
        if(start >= end || end > data.size())
        {
            ThrowDamaged();
        }
        const QByteArrayView item = data.sliced(start, end - start);
        const qsizetype nameSize = static_cast<quint8>(item.front());
        if(nameSize >= item.size())
        {
            ThrowDamaged();
        }
        NEntry entry;
        entry.name = item.sliced(1, nameSize).toByteArray();
        ReadValues(entry, item.sliced(1 + nameSize));
        this->entries.push_back(std::move(entry));
    }
}

void NMobiIndex::ReadValues(NEntry& entry, const QByteArrayView data) const
{
    struct NFound
    {
        const NTag* tag = nullptr;
        quint32 count = 0;
        bool isBytes = false; // The count is about bytes, not values.
    };
    std::vector<NFound> found;
    qsizetype flagPos = 0;
    qsizetype pos = this->flagCount;
    for(const NTag& tag : this->tags)
    {
        if(tag.isEnd)
        {
            flagPos++;
            continue;
        }
        if(flagPos >= data.size())
        {
            ThrowDamaged();
        }
        const quint8 bits = static_cast<quint8>(data[flagPos]) & tag.mask;
        if(bits == 0)
        {
            continue;
        }
        // All bits of a wide mask say that the size follows.
        const bool isBytes = bits == tag.mask && std::popcount(tag.mask) > 1;
        const quint32 count = isBytes ? ReadNumber(data, pos) : static_cast<quint32>(bits >> std::countr_zero(tag.mask));
        found.push_back({ &tag, count, isBytes });
    }
    for(const NFound& item : found)
    {
        std::vector<quint32>& values = entry.values[item.tag->tag];
        if(item.isBytes)
        {
            const qsizetype end = pos + item.count;
            while(pos < end)
            {
                values.push_back(ReadNumber(data, pos));
            }
        }
        else
        {
            for(quint32 index = 0; index < item.count * item.tag->valueCount; index++)
            {
                values.push_back(ReadNumber(data, pos));
            }
        }
    }
}

}
