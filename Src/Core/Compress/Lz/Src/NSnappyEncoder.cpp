#include "NSnappyEncoder.h"

#include <QtEndian>

#include "NCrc32c.h"
#include "NMatchFinder.h"
#include "NSnappyDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr size_t CHUNK_SIZE = 65536; // the format allows no more

void AddCopy(std::vector<quint8>& out, NMatch match)
{
    constexpr quint32 MAX_LENGTH = 64;
    constexpr quint32 MAX_SHORT_LENGTH = 11;
    constexpr quint32 MAX_SHORT_DISTANCE = 2047;
    constexpr quint32 MIN_LENGTH = 4;
    while(match.length > 0)
    {
        // The last part keeps at least 4 bytes, which have a short form.
        const quint32 length = match.length > MAX_LENGTH ? std::min(MAX_LENGTH, match.length - MIN_LENGTH) : match.length;
        if(length >= MIN_LENGTH && length <= MAX_SHORT_LENGTH && match.distance <= MAX_SHORT_DISTANCE)
        {
            out.push_back(static_cast<quint8>(1 | (length - MIN_LENGTH) << 2 | match.distance >> 8 << 5));
            out.push_back(static_cast<quint8>(match.distance));
        }
        else
        {
            out.push_back(static_cast<quint8>(2 | (length - 1) << 2));
            out.push_back(static_cast<quint8>(match.distance));
            out.push_back(static_cast<quint8>(match.distance >> 8));
        }
        match.length -= length;
    }
}

void AddLiterals(std::vector<quint8>& out, std::span<const quint8> literals)
{
    constexpr size_t MAX_SHORT = 60;
    if(literals.empty())
    {
        return;
    }
    const size_t code = literals.size() - 1;
    if(code < MAX_SHORT)
    {
        out.push_back(static_cast<quint8>(code << 2));
    }
    else if(code <= 0xFF)
    {
        out.push_back(static_cast<quint8>(MAX_SHORT << 2));
        out.push_back(static_cast<quint8>(code));
    }
    else
    {
        out.push_back(static_cast<quint8>((MAX_SHORT + 1) << 2));
        out.push_back(static_cast<quint8>(code));
        out.push_back(static_cast<quint8>(code >> 8));
    }
    out.insert(out.end(), literals.begin(), literals.end());
}

std::vector<quint8> PackChunk(std::span<const quint8> data, const NPackLevel level)
{
    std::vector<quint8> out;
    for(size_t size = data.size(); size > 0 || out.empty(); size >>= 7)
    {
        out.push_back(static_cast<quint8>((size & 0x7F) | (size > 0x7F ? 0x80 : 0)));
    }
    const quint32 depth = level == NPackLevel::BEST ? 256 : level == NPackLevel::FAST ? 4
                                                                                      : 24;
    NChainFinder finder(data, { static_cast<quint32>(CHUNK_SIZE) - 1, depth, 256, 0xFFFFFFFF, false });
    size_t literalStart = 0;
    size_t pos = 0;
    while(pos < data.size())
    {
        NMatch match = finder.Find(pos, 0);
        if(match.length == 0)
        {
            pos++;
            continue;
        }
        while(level != NPackLevel::FAST && pos + 1 < data.size())
        {
            const NMatch next = finder.Find(pos + 1, match.length + 1);
            if(next.length == 0)
            {
                break;
            }
            pos++;
            match = next;
        }
        AddLiterals(out, data.subspan(literalStart, pos - literalStart));
        AddCopy(out, match);
        pos += match.length;
        literalStart = pos;
    }
    AddLiterals(out, data.subspan(literalStart));
    return out;
}

}

NSnappyEncoder::NSnappyEncoder(const NPackLevel level)
    : level(level)
{
}

size_t NSnappyEncoder::GetBlockSize() const
{
    return CHUNK_SIZE * 16;
}

void NSnappyEncoder::Begin(NByteSink& sink)
{
    sink.Write(NSnappyDecoder::MAGIC.toByteArray());
}

NOrderedPool::NStep NSnappyEncoder::Encode(std::span<const quint8> data, [[maybe_unused]] const size_t historySize, [[maybe_unused]] const bool isLast, NByteSink& sink)
{
    std::vector<quint8> out;
    for(size_t pos = 0; pos < data.size(); pos += CHUNK_SIZE)
    {
        const std::span<const quint8> plain = data.subspan(pos, std::min(CHUNK_SIZE, data.size() - pos));
        const std::vector<quint8> packed = PackChunk(plain, this->level);
        const bool isPacked = packed.size() < plain.size();
        const std::span<const quint8> chunk = isPacked ? std::span<const quint8>(packed) : plain;
        std::array<quint8, 2 * sizeof(quint32)> header;
        qToLittleEndian(static_cast<quint32>(chunk.size() + sizeof(quint32)) << 8 | (isPacked ? 0U : 1U), header.data());
        qToLittleEndian(NSnappyDecoder::MaskCrc(NCrc32c::Update(0, plain.data(), plain.size())), header.data() + sizeof(quint32));
        out.insert(out.end(), header.begin(), header.end());
        out.insert(out.end(), chunk.begin(), chunk.end());
    }
    Advance(data.size());
    return [out = std::move(out), &sink]
    {
        sink.Write(out);
    };
}

}
