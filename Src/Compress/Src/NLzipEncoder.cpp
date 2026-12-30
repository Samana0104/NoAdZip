#include "NLzipEncoder.h"

#include <QtEndian>

#include "NCrc32.h"

namespace NoAdZip
{

NLzipEncoder::NLzipEncoder(NPackLevel level)
    : settings(NLzmaPacker::GetSettings(level))
{
}

size_t NLzipEncoder::GetBlockSize() const
{
    return this->settings.blockSize;
}

quint64 NLzipEncoder::GetBlockMemory() const
{
    const quint64 memory = NLzmaPacker::GetMemory(this->settings);
    return memory;
}

NOrderedPool::NStep NLzipEncoder::Encode(std::span<const quint8> data, [[maybe_unused]] size_t historySize, [[maybe_unused]] bool isLast, NByteSink& sink)
{
    const quint8 dictionaryBits = static_cast<quint8>(std::countr_zero(this->settings.dictionarySize)); // a power of two
    const std::array<quint8, 6> header{ 'L', 'Z', 'I', 'P', 1, dictionaryBits };
    std::vector<quint8> packed = NLzmaPacker(data, this->settings, this->monitor).PackLzma();

    std::array<quint8, 20> trailer;
    qToLittleEndian(NCrc32::Update(0, data.data(), data.size()), trailer.data());
    qToLittleEndian(static_cast<quint64>(data.size()), trailer.data() + 4);
    qToLittleEndian(static_cast<quint64>(header.size() + packed.size() + trailer.size()), trailer.data() + 12);
    return [header, packed = std::move(packed), trailer, &sink]
    {
        sink.Write(header);
        sink.Write(packed);
        sink.Write(trailer);
    };
}

}
