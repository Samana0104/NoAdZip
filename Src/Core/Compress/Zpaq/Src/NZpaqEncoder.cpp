#include "NZpaqEncoder.h"

#include <QCryptographicHash>

#include "NByteBuilder.h"
#include "NZpaqBlock.h"

namespace NoAdZip
{

namespace
{

using NKind = NZpaqModel::NKind;
using NComponent = NZpaqModel::NComponent;

// The codes of the small programs that compute the contexts. A is the last byte at the start.
constexpr quint8 NEXT_C = 17;        // c++
constexpr quint8 STORE_C = 104;      // *c=a
constexpr quint8 LOAD_C = 69;        // a=*c
constexpr quint8 B_FROM_C = 74;      // b=c
constexpr quint8 BACK_B = 10;        // b--
constexpr quint8 CLEAR_A = 4;        // a=0
constexpr quint8 CLEAR_D = 28;       // d=0
constexpr quint8 NEXT_D = 25;        // d++
constexpr quint8 HASH = 59;          // adds *b to the hash in a
constexpr quint8 SET_CONTEXT = 112;  // *d=a
constexpr quint8 CLEAR_CONTEXT = 52; // *d=0
constexpr quint8 HASH_CONTEXT = 60;  // adds a to the hash in *d
constexpr quint8 OR_NUMBER = 191;    // a|=N
constexpr quint8 IS_ABOVE = 239;     // a>N
constexpr quint8 JUMP_IF_NOT = 47;   // by N bytes
constexpr quint8 JUMP = 63;
constexpr quint8 HALT = 56;

// Encodes the bits with their predictions.
class NBitWriter final
{
public:
    explicit NBitWriter(std::vector<quint8>& out)
        : out(out)
    {
    }

    // probability: of a 1, with 16 bits
    void Write(int bit, int probability)
    {
        constexpr quint32 TOP_BYTE = 1U << 24;
        constexpr int TOP_SHIFT = 24;
        const quint32 middle = this->low + static_cast<quint32>(static_cast<quint64>(this->high - this->low) * static_cast<quint32>(probability) >> 16);
        if(bit == 1)
        {
            this->high = middle;
        }
        else
        {
            this->low = middle + 1;
        }
        while((this->high ^ this->low) < TOP_BYTE)
        {
            this->out.push_back(static_cast<quint8>(this->high >> TOP_SHIFT));
            this->high = this->high << 8 | 0xFF;
            this->low = std::max<quint32>(this->low << 8, 1);
        }
    }

private:
    std::vector<quint8>& out;
    quint32 low = 1;
    quint32 high = 0xFFFFFFFF;
};

}

NZpaqEncoder::NZpaqEncoder(NPackLevel level, const NPackMonitor* monitor)
    : method(MakeMethod(level))
    , monitor(monitor)
{
}

// A chain of bit histories, each of which refines the prediction of a shorter context, next to the longest match. A mixer puts them together.
NZpaqEncoder::NMethod NZpaqEncoder::MakeMethod(NPackLevel level)
{
    constexpr quint8 MATCH_BITS = 22;
    constexpr quint8 BUFFER_BITS = 24;
    constexpr quint8 MIX_RATE = 24;
    constexpr quint8 WHOLE_BYTE = 255;
    struct NSizes
    {
        std::vector<quint8> orders; // how many bytes back the contexts go
        quint8 matchOrder;
        quint8 historyBits;
        bool hasWords;
    };
    NSizes sizes{ { 1, 2, 3, 4, 6 }, 8, 17, false };
    if(level == NPackLevel::FAST)
    {
        sizes = { { 2, 4 }, 7, 16, false };
    }
    else if(level == NPackLevel::BEST)
    {
        sizes = { { 0, 1, 2, 3, 4, 5, 6 }, 9, 19, true };
    }

    NMethod made;
    made.hashBits = 4;
    made.memoryBits = 4;
    made.program = { NEXT_C, STORE_C, B_FROM_C, CLEAR_A, CLEAR_D };
    quint8 order = 0;
    const auto addContext = [&made, &order](quint8 wantedOrder)
    {
        for(; order < wantedOrder; order++)
        {
            made.program.insert(made.program.end(), { HASH, BACK_B });
        }
        made.program.insert(made.program.end(), { SET_CONTEXT, NEXT_D });
    };
    for(const quint8 wantedOrder : sizes.orders)
    {
        const quint8 index = static_cast<quint8>(made.components.size());
        const quint8 bits = std::min<quint8>(sizes.historyBits, static_cast<quint8>(2 + wantedOrder * 7));
        made.components.push_back(index == 0 ? NComponent{ NKind::HISTORY, { bits } } : NComponent{ NKind::HISTORY_MIX, { bits, static_cast<quint8>(index - 1) } });
        addContext(wantedOrder);
    }
    made.components.push_back({ NKind::MATCH, { MATCH_BITS, BUFFER_BITS } });
    addContext(sizes.matchOrder);
    if(sizes.hasWords)
    {
        // The letters since the last other sign, without a difference between large and small ones
        constexpr quint8 SMALL_LETTERS = 0x20;
        constexpr quint8 LAST_OTHER = 0x60;
        made.components.push_back({ NKind::HISTORY, { sizes.historyBits } });
        made.program.insert(made.program.end(), { LOAD_C, OR_NUMBER, SMALL_LETTERS, IS_ABOVE, LAST_OTHER, JUMP_IF_NOT, 3, HASH_CONTEXT, JUMP, 1, CLEAR_CONTEXT, NEXT_D });
    }
    const quint8 inputCount = static_cast<quint8>(made.components.size());
    made.components.push_back({ NKind::MIX, { 8, 0, inputCount, MIX_RATE, WHOLE_BYTE } });
    if(level == NPackLevel::BEST)
    {
        // A second mixer that also knows the last byte, and the average of both
        constexpr quint8 SECOND_BITS = 16;
        constexpr quint8 AVERAGE_RATE = 24;
        constexpr int BYTE_SHIFT = 8;
        constexpr quint8 SHIFT_LEFT = 207; // a<<=N
        made.components.push_back({ NKind::MIX, { SECOND_BITS, 0, inputCount, MIX_RATE, WHOLE_BYTE } });
        made.components.push_back({ NKind::MIX_TWO, { 8, inputCount, static_cast<quint8>(inputCount + 1), AVERAGE_RATE, WHOLE_BYTE } });
        made.program.insert(made.program.end(), { NEXT_D, LOAD_C, SHIFT_LEFT, BYTE_SHIFT, SET_CONTEXT });
    }
    made.program.push_back(HALT);
    return made;
}

quint64 NZpaqEncoder::GetMemory() const
{
    const quint64 memory = NZpaqModel::GetMemory(this->method.components);
    return memory;
}

// The start of the block and of its segment
std::vector<quint8> NZpaqEncoder::MakeStart(const NMethod& method, const QByteArray& name, const QByteArray& comment)
{
    constexpr quint8 LEVEL_WITH_MODEL = 1;
    constexpr quint8 LEVEL_STORED = 2;
    constexpr quint8 TYPE = 1;
    constexpr quint8 SEGMENT_START = 1;
    NByteBuilder header;
    header.AddU8(static_cast<quint8>(method.hashBits));
    header.AddU8(static_cast<quint8>(method.memoryBits));
    header.AddU8(0); // the same for a filter, which these blocks do not have
    header.AddU8(0);
    header.AddU8(static_cast<quint8>(method.components.size()));
    for(const NComponent& component : method.components)
    {
        const quint8 kind = static_cast<quint8>(component.kind);
        header.AddU8(kind);
        header.AddBytes(std::span(component.args).first(NZpaqModel::GetDescriptionSize(kind) - 1));
    }
    header.AddU8(0);
    header.AddBytes(method.program);
    header.AddU8(0);

    NByteBuilder out;
    out.AddBytes(NZpaqBlock::GetMark());
    out.AddU8(method.components.empty() ? LEVEL_STORED : LEVEL_WITH_MODEL);
    out.AddU8(TYPE);
    out.AddLe(static_cast<quint16>(header.GetBytes().size()));
    out.AddBytes(header.GetBytes());
    out.AddU8(SEGMENT_START);
    out.AddBytes(name);
    out.AddU8(0);
    out.AddBytes(comment);
    out.AddU8(0);
    out.AddU8(0);
    return out.GetBytes();
}

void NZpaqEncoder::Finish(std::vector<quint8>& block, std::span<const quint8> data, bool hasChecksum)
{
    constexpr quint8 END_WITH_HASH = 253;
    constexpr quint8 END_WITHOUT_HASH = 254;
    constexpr quint8 BLOCK_END = 255;
    constexpr size_t END_SIZE = 4;
    block.insert(block.end(), END_SIZE, 0);
    block.push_back(hasChecksum ? END_WITH_HASH : END_WITHOUT_HASH);
    if(hasChecksum)
    {
        const QByteArray hash = QCryptographicHash::hash(QByteArrayView(data.data(), static_cast<qsizetype>(data.size())), QCryptographicHash::Sha1);
        block.insert(block.end(), hash.begin(), hash.end());
    }
    block.push_back(BLOCK_END);
}

std::vector<quint8> NZpaqEncoder::MakeStored(const QByteArray& name, const QByteArray& comment, std::span<const quint8> data, bool hasChecksum)
{
    std::vector<quint8> block = MakeStart({}, name, comment);
    NByteBuilder size;
    size.AddBe(static_cast<quint32>(data.size() + 1));
    size.AddU8(0); // there is no filter
    block.reserve(block.size() + size.GetBytes().size() + data.size() + 64);
    block.insert(block.end(), size.GetBytes().begin(), size.GetBytes().end());
    block.insert(block.end(), data.begin(), data.end());
    Finish(block, data, hasChecksum);
    return block;
}

std::vector<quint8> NZpaqEncoder::Store(const QByteArray& name, const QByteArray& comment, std::span<const quint8> data)
{
    std::vector<quint8> block = MakeStored(name, comment, data, false);
    return block;
}

bool NZpaqEncoder::IsRandom(std::span<const quint8> data)
{
    constexpr double MIN_BITS = 7.97;      // for each byte
    constexpr size_t MIN_SIZE = 64 * 1024; // less says little
    if(data.size() < MIN_SIZE)
    {
        return false;
    }
    std::array<size_t, 256> counts{};
    for(const quint8 value : data)
    {
        counts[value]++;
    }
    double bits = 0;
    for(const size_t count : counts)
    {
        const double share = static_cast<double>(count) / static_cast<double>(data.size());
        bits -= count > 0 ? share * std::log2(share) : 0;
    }
    return bits > MIN_BITS;
}

std::vector<quint8> NZpaqEncoder::Pack(const QByteArray& name, const QByteArray& comment, std::span<const quint8> data) const
{
    constexpr size_t REPORT_SIZE = 64 * 1024;
    constexpr int BITS = 8;
    if(IsRandom(data))
    {
        if(this->monitor)
        {
            this->monitor->Advance(data.size());
        }
        std::vector<quint8> stored = MakeStored(name, comment, data, true);
        return stored;
    }
    std::vector<quint8> block = MakeStart(this->method, name, comment);
    NZpaqModel model(this->method.components, NZpaqMachine(this->method.program, this->method.hashBits, this->method.memoryBits));
    NBitWriter writer(block);
    const auto writeByte = [&model, &writer](quint8 value)
    {
        writer.Write(0, 0); // the data goes on
        for(int shift = BITS - 1; shift >= 0; shift--)
        {
            const int bit = value >> shift & 1;
            writer.Write(bit, model.Predict() * 2 + 1);
            model.Update(bit);
        }
    };
    writeByte(0); // there is no filter
    for(size_t start = 0; start < data.size(); start += REPORT_SIZE)
    {
        const std::span<const quint8> part = data.subspan(start, std::min(REPORT_SIZE, data.size() - start));
        for(const quint8 value : part)
        {
            writeByte(value);
        }
        if(this->monitor)
        {
            this->monitor->Advance(part.size());
        }
    }
    writer.Write(1, 0);
    Finish(block, data, true);
    return block;
}

}
