#include "NLzma2Encoder.h"

namespace NoAdZip
{

NLzma2Encoder::NLzma2Encoder(NPackLevel level)
    : settings(NLzmaPacker::GetSettings(level))
{
}

quint8 NLzma2Encoder::GetDictionaryProperty(quint32 dictionarySize)
{
    constexpr quint8 MAX_PROPERTY = 40;
    quint8 property = 0;
    while(property < MAX_PROPERTY && ((2U | (property & 1U)) << (property / 2 + 11)) < dictionarySize)
    {
        property++;
    }
    return property;
}

quint8 NLzma2Encoder::GetDictionaryProperty() const
{
    const quint8 property = GetDictionaryProperty(this->settings.dictionarySize);
    return property;
}

size_t NLzma2Encoder::GetBlockSize() const
{
    return this->settings.blockSize;
}

quint64 NLzma2Encoder::GetBlockMemory() const
{
    const quint64 memory = NLzmaPacker::GetMemory(this->settings);
    return memory;
}

void NLzma2Encoder::Finish(NByteSink& sink)
{
    constexpr std::array<quint8, 1> END_MARK{ 0 };
    sink.Write(END_MARK);
}

NOrderedPool::NStep NLzma2Encoder::Encode(std::span<const quint8> data, [[maybe_unused]] size_t historySize, [[maybe_unused]] bool isLast, NByteSink& sink)
{
    return [packed = NLzmaPacker(data, this->settings, this->monitor).PackLzma2(), &sink]
    {
        sink.Write(packed);
    };
}

}
