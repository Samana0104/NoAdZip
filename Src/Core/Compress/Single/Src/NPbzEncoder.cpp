#include "NPbzEncoder.h"

#include <QtEndian>

#include "NLzfseEncoder.h"
#include "NParallelEncoder.h"
#include "NXzEncoder.h"

namespace NoAdZip
{

NPbzEncoder::NPbzEncoder(const NMethod method, const NPackLevel level)
    : method(method)
    , level(level)
{
}

size_t NPbzEncoder::GetBlockSize() const
{
    constexpr size_t LZFSE_SIZE = 4 * 1024 * 1024;
    constexpr size_t LZMA_SIZE = 16 * 1024 * 1024;
    return this->method == NMethod::LZMA ? LZMA_SIZE : LZFSE_SIZE;
}

quint64 NPbzEncoder::GetBlockMemory() const
{
    const quint64 memory = this->method == NMethod::LZMA ? NXzEncoder(this->level).GetBlockMemory() : 0;
    return memory;
}

void NPbzEncoder::Begin(NByteSink& sink)
{
    sink.Write(this->method == NMethod::LZMA ? QByteArrayLiteral("pbzx") : QByteArrayLiteral("pbze"));
    std::array<quint8, sizeof(quint64)> size;
    qToBigEndian(static_cast<quint64>(GetBlockSize()), size.data());
    sink.Write(size);
}

NOrderedPool::NStep NPbzEncoder::Encode(std::span<const quint8> data, [[maybe_unused]] const size_t historySize, [[maybe_unused]] const bool isLast, NByteSink& sink)
{
    if(data.empty())
    {
        return {};
    }
    std::vector<quint8> packed;
    if(this->method == NMethod::LZMA)
    {
        NXzEncoder encoder(this->level);
        packed = NParallelEncoder::Pack(data, encoder);
    }
    else
    {
        NLzfseEncoder encoder(this->level);
        packed = NParallelEncoder::Pack(data, encoder);
    }
    if(packed.size() >= data.size())
    {
        packed.assign(data.begin(), data.end());
    }
    Advance(data.size());
    return [packed = std::move(packed), size = data.size(), &sink]
    {
        std::array<quint8, 2 * sizeof(quint64)> header;
        qToBigEndian(static_cast<quint64>(size), header.data());
        qToBigEndian(static_cast<quint64>(packed.size()), header.data() + sizeof(quint64));
        sink.Write(header);
        sink.Write(packed);
    };
}

}
