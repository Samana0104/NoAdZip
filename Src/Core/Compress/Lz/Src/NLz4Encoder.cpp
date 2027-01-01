#include "NLz4Encoder.h"

#include "NMatchFinder.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 MAGIC = 0x184D2204;
constexpr size_t BLOCK_SIZE = 4 * 1024 * 1024;
constexpr quint8 FLAGS = 0x64;         // version 1, independent blocks, content checksum
constexpr quint8 BLOCK_SIZE_ID = 0x70; // 4 MB
constexpr quint32 STORED_BIT = 1U << 31;
constexpr quint32 MIN_MATCH = 4;
constexpr quint32 WINDOW_SIZE = 0xFFFF;
constexpr size_t LAST_LITERALS = 5;  // the last bytes are always literals
constexpr size_t MATCH_END_GAP = 12; // no match starts in the last bytes
constexpr quint32 MAX_TOKEN = 15;    // longer counts continue in extra bytes
constexpr quint32 HASH_FACTOR = 0x9E3779B1;
constexpr unsigned FAST_HASH_BITS = 14;

class NLz4Packer final
{
public:
    explicit NLz4Packer(std::span<const quint8> data)
        : data(data)
        , matchEnd(data.size() > MATCH_END_GAP ? data.size() - MATCH_END_GAP : 0)
    {
        this->out.reserve(data.size() / 2 + 16);
    }

    [[nodiscard]] std::vector<quint8> Pack(NPackLevel level)
    {
        if(level == NPackLevel::FAST)
        {
            ParseFast();
        }
        else
        {
            ParseLazy(level);
        }
        AddSequence(this->data.size(), {});
        return std::move(this->out);
    }

private:
    // Looks at one earlier position only, and takes bigger steps through data without matches.
    void ParseFast()
    {
        constexpr unsigned STEP_SHIFT = 6;
        std::array<quint32, size_t{ 1 } << FAST_HASH_BITS> heads{}; // position plus 1
        const quint8* const bytes = this->data.data();
        size_t pos = 0;
        size_t missCount = 0;
        while(pos < this->matchEnd)
        {
            const quint32 value = qFromLittleEndian<quint32>(bytes + pos);
            quint32& head = heads[(value * HASH_FACTOR) >> (32 - FAST_HASH_BITS)];
            const quint32 candidate = head;
            head = static_cast<quint32>(pos) + 1;
            if(candidate == 0 || pos - (candidate - 1) > WINDOW_SIZE || qFromLittleEndian<quint32>(bytes + candidate - 1) != value)
            {
                missCount++;
                pos += 1 + (missCount >> STEP_SHIFT);
                continue;
            }
            missCount = 0;
            size_t start = candidate - 1;
            // The bytes before the match may be equal too.
            while(pos > this->literalStart && start > 0 && bytes[pos - 1] == bytes[start - 1])
            {
                pos--;
                start--;
            }
            const size_t length = NMatchFinder::CountEqual(bytes + start, bytes + pos, this->data.size() - LAST_LITERALS - pos);
            AddSequence(pos, { static_cast<quint32>(length), static_cast<quint32>(pos - start) });
            pos += length;
        }
    }

    void ParseLazy(NPackLevel level)
    {
        if(this->matchEnd == 0)
        {
            return;
        }
        const quint32 depth = level == NPackLevel::BEST ? 512 : 24;
        // Matches must leave the last bytes alone.
        NChainFinder finder(this->data.first(this->data.size() - LAST_LITERALS), { WINDOW_SIZE, depth, 512, 0xFFFFFFFF, false });
        size_t pos = 0;
        while(pos < this->matchEnd)
        {
            NMatch match = finder.Find(pos, 0);
            if(match.length == 0)
            {
                pos++;
                continue;
            }
            while(pos + 1 < this->matchEnd)
            {
                const NMatch next = finder.Find(pos + 1, match.length + 1);
                if(next.length == 0)
                {
                    break;
                }
                pos++;
                match = next;
            }
            AddSequence(pos, match);
            pos += match.length;
        }
    }

    // Adds the literals before a match, and the match. The last sequence has no match.
    void AddSequence(size_t pos, const NMatch& match)
    {
        const size_t literalCount = pos - this->literalStart;
        const size_t matchCode = match.length > 0 ? match.length - MIN_MATCH : 0;
        const size_t token = (std::min<size_t>(literalCount, MAX_TOKEN) << 4) | std::min<size_t>(matchCode, MAX_TOKEN);
        this->out.push_back(static_cast<quint8>(token));
        AddCount(literalCount);
        const auto literals = this->data.subspan(this->literalStart, literalCount);
        this->out.insert(this->out.end(), literals.begin(), literals.end());
        if(match.length > 0)
        {
            this->out.push_back(static_cast<quint8>(match.distance));
            this->out.push_back(static_cast<quint8>(match.distance >> 8));
            AddCount(matchCode);
        }
        this->literalStart = pos + match.length;
    }

    void AddCount(size_t count)
    {
        if(count >= MAX_TOKEN)
        {
            count -= MAX_TOKEN;
            for(; count >= 0xFF; count -= 0xFF)
            {
                this->out.push_back(0xFF);
            }
            this->out.push_back(static_cast<quint8>(count));
        }
    }

    std::span<const quint8> data;
    size_t matchEnd;
    size_t literalStart = 0;
    std::vector<quint8> out;
};

void WriteLe32(NByteSink& sink, quint32 value)
{
    std::array<quint8, 4> bytes;
    qToLittleEndian(value, bytes.data());
    sink.Write(bytes);
}

}

NLz4Encoder::NLz4Encoder(NPackLevel level)
    : level(level)
{
}

size_t NLz4Encoder::GetBlockSize() const
{
    return BLOCK_SIZE;
}

void NLz4Encoder::Begin(NByteSink& sink)
{
    WriteLe32(sink, MAGIC);
    const std::array<quint8, 2> descriptor{ FLAGS, BLOCK_SIZE_ID };
    NXxHash32 hash;
    hash.Update(descriptor.data(), descriptor.size());
    const std::array<quint8, 3> header{ FLAGS, BLOCK_SIZE_ID, static_cast<quint8>(hash.GetResult() >> 8) };
    sink.Write(header);
}

void NLz4Encoder::AddOriginal(std::span<const quint8> data)
{
    this->contentHash.Update(data.data(), data.size());
}

void NLz4Encoder::Finish(NByteSink& sink)
{
    WriteLe32(sink, 0);
    WriteLe32(sink, this->contentHash.GetResult());
}

std::vector<quint8> NLz4Encoder::PackBlock(std::span<const quint8> data, NPackLevel level)
{
    const std::vector<quint8> packed = NLz4Packer(data).Pack(level);
    return packed;
}

NOrderedPool::NStep NLz4Encoder::Encode(std::span<const quint8> data, [[maybe_unused]] size_t historySize, [[maybe_unused]] bool isLast, NByteSink& sink)
{
    if(data.empty())
    {
        return {}; // a block of size 0 would be the end mark
    }
    std::vector<quint8> packed = PackBlock(data, this->level);
    quint32 size = static_cast<quint32>(packed.size());
    if(packed.size() >= data.size())
    {
        packed.assign(data.begin(), data.end());
        size = static_cast<quint32>(data.size()) | STORED_BIT;
    }
    Advance(data.size());
    return [packed = std::move(packed), size, &sink]
    {
        WriteLe32(sink, size);
        sink.Write(packed);
    };
}

}
