#include "NRpmHeader.h"

#include "NByteBuilder.h"

namespace NoAdZip
{

namespace
{

template <typename TNumber>
QByteArray ToBytes(const std::vector<TNumber>& values)
{
    NByteBuilder builder;
    for(const TNumber value : values)
    {
        builder.AddBe(value);
    }
    const std::vector<quint8>& bytes = builder.GetBytes();
    return QByteArray(reinterpret_cast<const char*>(bytes.data()), static_cast<qsizetype>(bytes.size()));
}

}

NRpmHeader::NRpmHeader(quint32 region)
    : region(region)
{
}

void NRpmHeader::Add(quint32 tag, NType type, size_t count, const QByteArray& data)
{
    if(count > 0)
    {
        this->fields.insert_or_assign(tag, NField{ type, static_cast<quint32>(count), data });
    }
}

void NRpmHeader::AddText(quint32 tag, const QByteArray& text)
{
    Add(tag, NType::STRING, 1, text + '\0');
}

void NRpmHeader::AddLocalText(quint32 tag, const QByteArray& text)
{
    Add(tag, NType::LOCAL_STRING, 1, text + '\0');
}

void NRpmHeader::AddTexts(quint32 tag, const std::vector<QByteArray>& texts)
{
    QByteArray data;
    for(const QByteArray& text : texts)
    {
        data += text + '\0';
    }
    Add(tag, NType::STRING_ARRAY, texts.size(), data);
}

void NRpmHeader::AddBytes(quint32 tag, const QByteArray& data)
{
    Add(tag, NType::BINARY, static_cast<size_t>(data.size()), data);
}

void NRpmHeader::AddShorts(quint32 tag, const std::vector<quint16>& values)
{
    Add(tag, NType::INT16, values.size(), ToBytes(values));
}

void NRpmHeader::AddNumbers(quint32 tag, const std::vector<quint32>& values)
{
    Add(tag, NType::INT32, values.size(), ToBytes(values));
}

void NRpmHeader::AddLongs(quint32 tag, const std::vector<quint64>& values)
{
    Add(tag, NType::INT64, values.size(), ToBytes(values));
}

QByteArray NRpmHeader::Build() const
{
    constexpr quint32 MAGIC = 0x8EADE801;
    constexpr quint32 ENTRY_SIZE = 16;
    NByteBuilder index;
    NByteBuilder data;
    const auto addEntry = [](NByteBuilder& builder, quint32 tag, NType type, quint32 offset, quint32 count)
    {
        builder.AddBe(tag);
        builder.AddBe(static_cast<quint32>(type));
        builder.AddBe(offset);
        builder.AddBe(count);
    };
    for(const auto& [tag, field] : this->fields)
    {
        const size_t alignment = field.type == NType::INT16 ? sizeof(quint16) : field.type == NType::INT32 ? sizeof(quint32)
                                                                            : field.type == NType::INT64   ? sizeof(quint64)
                                                                                                           : 1;
        data.Pad(alignment);
        addEntry(index, tag, field.type, static_cast<quint32>(data.GetBytes().size()), field.count);
        data.AddBytes(field.data);
    }
    // The region has a copy of its entry at the end of the data, which points back over the index.
    const quint32 entryCount = static_cast<quint32>(this->fields.size()) + 1;
    const quint32 regionPos = static_cast<quint32>(data.GetBytes().size());
    addEntry(data, this->region, NType::BINARY, 0 - entryCount * ENTRY_SIZE, ENTRY_SIZE);

    NByteBuilder header;
    header.AddBe(MAGIC);
    header.AddBe(quint32{ 0 });
    header.AddBe(entryCount);
    header.AddBe(static_cast<quint32>(data.GetBytes().size()));
    addEntry(header, this->region, NType::BINARY, regionPos, ENTRY_SIZE);
    header.AddBytes(index.GetBytes());
    header.AddBytes(data.GetBytes());
    const std::vector<quint8>& bytes = header.GetBytes();
    return QByteArray(reinterpret_cast<const char*>(bytes.data()), static_cast<qsizetype>(bytes.size()));
}

}
