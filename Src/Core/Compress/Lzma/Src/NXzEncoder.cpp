#include "NXzEncoder.h"

#include <QtEndian>

#include "NCrc32.h"
#include "NCrc64.h"
#include "NLzma2Encoder.h"

namespace NoAdZip
{

namespace
{

constexpr std::array<quint8, 6> HEADER_MAGIC{ 0xFD, '7', 'z', 'X', 'Z', 0 };
constexpr std::array<quint8, 2> FOOTER_MAGIC{ 'Y', 'Z' };
constexpr quint8 CHECK_NONE = 0;
constexpr quint8 CHECK_CRC64 = 4;
constexpr size_t ALIGNMENT = 4;
constexpr quint8 BLOCK_HAS_SIZES = 0xC0;
constexpr quint8 FILTER_LZMA2 = 0x21;

void AddNumber(std::vector<quint8>& out, quint64 value)
{
    while(value >= 0x80)
    {
        out.push_back(static_cast<quint8>(value | 0x80));
        value >>= 7;
    }
    out.push_back(static_cast<quint8>(value));
}

void Pad(std::vector<quint8>& out)
{
    out.resize((out.size() + ALIGNMENT - 1) / ALIGNMENT * ALIGNMENT);
}

template <typename TNumber>
void AddLe(std::vector<quint8>& out, TNumber value)
{
    out.resize(out.size() + sizeof(TNumber));
    qToLittleEndian(value, out.data() + out.size() - sizeof(TNumber));
}

void AddCrc32(std::vector<quint8>& out, size_t start = 0)
{
    AddLe(out, NCrc32::Update(0, out.data() + start, out.size() - start));
}

}

NXzEncoder::NXzEncoder(NPackLevel level, bool hasChecksum, quint32 maxDictionarySize)
    : settings(NLzmaPacker::GetSettings(level))
    , streamFlags{ 0, hasChecksum ? CHECK_CRC64 : CHECK_NONE }
{
    this->settings.dictionarySize = std::min(this->settings.dictionarySize, maxDictionarySize);
}

size_t NXzEncoder::GetBlockSize() const
{
    return this->settings.blockSize;
}

quint64 NXzEncoder::GetBlockMemory() const
{
    const quint64 memory = NLzmaPacker::GetMemory(this->settings);
    return memory;
}

void NXzEncoder::Begin(NByteSink& sink)
{
    std::vector<quint8> header(HEADER_MAGIC.begin(), HEADER_MAGIC.end());
    header.insert(header.end(), this->streamFlags.begin(), this->streamFlags.end());
    AddCrc32(header, HEADER_MAGIC.size());
    sink.Write(header);
}

void NXzEncoder::Finish(NByteSink& sink)
{
    std::vector<quint8> index{ 0 };
    AddNumber(index, this->records.size());
    for(const NRecord& record : this->records)
    {
        AddNumber(index, record.packedSize);
        AddNumber(index, record.size);
    }
    Pad(index);
    AddCrc32(index);
    sink.Write(index);

    std::vector<quint8> footer;
    AddLe(footer, static_cast<quint32>(index.size() / ALIGNMENT - 1));
    footer.insert(footer.end(), this->streamFlags.begin(), this->streamFlags.end());
    std::vector<quint8> checksum;
    AddLe(checksum, NCrc32::Update(0, footer.data(), footer.size()));
    checksum.insert(checksum.end(), footer.begin(), footer.end());
    checksum.insert(checksum.end(), FOOTER_MAGIC.begin(), FOOTER_MAGIC.end());
    sink.Write(checksum);
}

NOrderedPool::NStep NXzEncoder::Encode(std::span<const quint8> data, [[maybe_unused]] size_t historySize, [[maybe_unused]] bool isLast, NByteSink& sink)
{
    if(data.empty())
    {
        return {}; // an empty file has no blocks
    }
    std::vector<quint8> packed = NLzmaPacker(data, this->settings, this->monitor).PackLzma2();
    packed.push_back(0); // the end mark

    std::vector<quint8> header{ 0, BLOCK_HAS_SIZES };
    AddNumber(header, packed.size());
    AddNumber(header, data.size());
    header.insert(header.end(), { FILTER_LZMA2, 1, NLzma2Encoder::GetDictionaryProperty(this->settings.dictionarySize) });
    Pad(header);
    header[0] = static_cast<quint8>(header.size() / ALIGNMENT); // with the checksum, minus 1
    AddCrc32(header);

    const bool hasChecksum = this->streamFlags[1] != CHECK_NONE;
    const NRecord record{ header.size() + packed.size() + (hasChecksum ? sizeof(quint64) : 0), data.size() };
    Pad(packed);
    if(hasChecksum)
    {
        AddLe(packed, NCrc64::Update(0, data.data(), data.size()));
    }
    return [this, header = std::move(header), packed = std::move(packed), record, &sink]
    {
        sink.Write(header);
        sink.Write(packed);
        this->records.push_back(record);
    };
}

}
