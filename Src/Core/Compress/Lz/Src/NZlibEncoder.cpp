#include "NZlibEncoder.h"

#include "NByteBuilder.h"

namespace NoAdZip
{

namespace
{

constexpr quint16 HEADER = 0x789C; // a window of 32 KB

}

NZlibEncoder::NZlibEncoder(NPackLevel level)
    : deflate(level)
{
}

size_t NZlibEncoder::GetBlockSize() const
{
    const size_t size = this->deflate.GetBlockSize();
    return size;
}

size_t NZlibEncoder::GetHistorySize() const
{
    const size_t size = this->deflate.GetHistorySize();
    return size;
}

void NZlibEncoder::Begin(NByteSink& sink)
{
    NByteBuilder header;
    header.AddBe(HEADER);
    sink.Write(header.GetBytes());
}

void NZlibEncoder::AddOriginal(std::span<const quint8> data)
{
    this->sum = UpdateAdler(this->sum, data);
}

void NZlibEncoder::Finish(NByteSink& sink)
{
    NByteBuilder trailer;
    trailer.AddBe(this->sum);
    sink.Write(trailer.GetBytes());
}

NOrderedPool::NStep NZlibEncoder::Encode(std::span<const quint8> data, size_t historySize, bool isLast, NByteSink& sink)
{
    NOrderedPool::NStep step = this->deflate.Encode(data, historySize, isLast, sink);
    Advance(data.size() - historySize);
    return step;
}

std::vector<quint8> NZlibEncoder::Pack(std::span<const quint8> data, NPackLevel level)
{
    constexpr size_t HISTORY_SIZE = 32 * 1024;
    NByteBuilder packed;
    packed.AddBe(HEADER);
    size_t start = 0;
    do
    {
        const size_t history = std::min(start, HISTORY_SIZE);
        const size_t size = std::min(NDeflateEncoder::BLOCK_SIZE, data.size() - start);
        const bool isLast = start + size == data.size();
        packed.AddBytes(NDeflateEncoder::Pack(data.subspan(start - history, history + size), history, isLast, level));
        start += size;
    } while(start < data.size());
    packed.AddBe(UpdateAdler(1, data));
    return packed.GetBytes();
}

quint32 NZlibEncoder::UpdateAdler(quint32 sum, std::span<const quint8> data)
{
    constexpr quint32 BASE = 65521;
    constexpr size_t MAX_STEP = 5552; // so that the sums fit into 32 bits
    quint32 low = sum & 0xFFFF;
    quint32 high = sum >> 16;
    for(size_t start = 0; start < data.size(); start += MAX_STEP)
    {
        for(const quint8 value : data.subspan(start, std::min(MAX_STEP, data.size() - start)))
        {
            low += value;
            high += low;
        }
        low %= BASE;
        high %= BASE;
    }
    return high << 16 | low;
}

}
