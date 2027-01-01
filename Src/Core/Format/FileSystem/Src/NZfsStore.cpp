#include "NZfsStore.h"

#include <QCryptographicHash>

#include "NBlockCompressor.h"
#include "NZfsPool.h"

namespace NoAdZip
{

namespace
{

constexpr unsigned UNIT_SHIFT = 9; // of sizes and addresses
constexpr size_t COUNT_PLACE = 88;
constexpr size_t BIRTH_PLACE = 80;
constexpr size_t SUM_PLACE = 96;
constexpr size_t PROPS_PLACE = 48;
constexpr size_t COPY_SIZE = 16;

[[nodiscard]] constexpr quint64 AlignUp(quint64 value, quint64 unit)
{
    return (value + unit - 1) / unit * unit;
}

}

NZfsStore::NZfsStore(quint64 start, bool canPack, NUse use)
    : end(start)
    , canPack(canPack)
    , use(std::move(use))
{
}

std::vector<quint8> NZfsStore::Pack(NMethod method, std::span<const quint8> data, NPackLevel level)
{
    constexpr quint32 ZSTD_VERSION = 10507;
    constexpr quint8 ZSTD_LEVEL = 3;
    constexpr unsigned VERSION_SHIFT = 8;
    std::vector<quint8> packed;
    if(method == NMethod::STORED)
    {
        return packed;
    }
    const NBlockMethod kind = method == NMethod::LZ4 ? NBlockMethod::LZ4 : method == NMethod::ZSTD ? NBlockMethod::ZSTD_BARE
                                                                                                   : NBlockMethod::ZLIB;
    packed = NBlockCompressor::Pack(kind, data, level);
    if(method != NMethod::ZLIB)
    {
        NByteBuilder header;
        header.AddBe(static_cast<quint32>(packed.size()));
        if(method == NMethod::ZSTD)
        {
            header.AddBe((ZSTD_VERSION << VERSION_SHIFT) | ZSTD_LEVEL);
        }
        packed.insert(packed.begin(), header.GetBytes().begin(), header.GetBytes().end());
    }
    if(AlignUp(packed.size(), SECTOR_SIZE) >= data.size())
    {
        packed.clear();
    }
    return packed;
}

NZfsStore::NPointer NZfsStore::WriteData(std::span<const quint8> data, std::span<const quint8> packed, NMethod method)
{
    const bool isPacked = !packed.empty();
    const NPointer pointer = WriteBlock(isPacked ? packed : data, data.size(), isPacked ? method : NMethod::STORED, {}, 1);
    return pointer;
}

NZfsStore::NPointer NZfsStore::Write(const std::vector<quint8>& data, const NBlock& block)
{
    constexpr int COPIES = 2;
    const std::vector<quint8> packed = this->canPack ? Pack(NMethod::LZ4, data, NPackLevel::NORMAL) : std::vector<quint8>();
    const NPointer pointer = WriteBlock(packed.empty() ? data : packed, data.size(), packed.empty() ? NMethod::STORED : NMethod::LZ4, block, COPIES);
    return pointer;
}

quint64 NZfsStore::FindPlace(quint64 size)
{
    const quint64 partEnd = (this->end / PART_SIZE + 1) * PART_SIZE;
    const quint64 address = this->end + size > partEnd ? partEnd : this->end;
    this->end = address + size;
    if(!this->ranges.empty() && this->ranges.back().end == address)
    {
        this->ranges.back().end = this->end;
    }
    else
    {
        this->ranges.push_back({ address, this->end });
    }
    return address;
}

NZfsStore::NPointer NZfsStore::WriteBlock(std::span<const quint8> data, size_t plainSize, NMethod method, const NBlock& block, int copies)
{
    constexpr unsigned PACKED_SHIFT = 16;
    constexpr unsigned METHOD_SHIFT = 32;
    constexpr unsigned SUM_SHIFT = 40;
    constexpr unsigned TYPE_SHIFT = 48;
    constexpr unsigned LEVEL_SHIFT = 56;
    constexpr quint64 IS_LITTLE_ENDIAN = 1ULL << 63;
    constexpr quint64 FLETCHER_4 = 7;
    std::vector<quint8> bytes(data.begin(), data.end());
    const quint64 packedSize = method == NMethod::STORED ? plainSize : AlignUp(data.size(), SECTOR_SIZE);
    bytes.resize(static_cast<size_t>(packedSize));
    const std::array<quint64, 4> sum = NZfsPool::GetFletcher4(bytes);
    const quint64 diskSize = AlignUp(packedSize, SECTOR_SIZE);
    bytes.resize(static_cast<size_t>(diskSize));

    NPointer pointer{};
    for(int copy = 0; copy < copies; copy++)
    {
        const quint64 address = FindPlace(diskSize);
        this->use(address, bytes);
        quint8* const place = pointer.data() + static_cast<size_t>(copy) * COPY_SIZE;
        qToLittleEndian(diskSize >> UNIT_SHIFT, place);
        qToLittleEndian(address >> UNIT_SHIFT, place + sizeof(quint64));
    }
    const quint64 props = ((plainSize >> UNIT_SHIFT) - 1) | (((packedSize >> UNIT_SHIFT) - 1) << PACKED_SHIFT) | (static_cast<quint64>(method) << METHOD_SHIFT) | (FLETCHER_4 << SUM_SHIFT) | (static_cast<quint64>(block.type) << TYPE_SHIFT) | (static_cast<quint64>(block.level) << LEVEL_SHIFT) | IS_LITTLE_ENDIAN;
    qToLittleEndian(props, pointer.data() + PROPS_PLACE);
    qToLittleEndian(TRANSACTION, pointer.data() + BIRTH_PLACE);
    qToLittleEndian(block.count, pointer.data() + COUNT_PLACE);
    qToLittleEndian<quint64>(sum.data(), static_cast<qsizetype>(sum.size()), pointer.data() + SUM_PLACE);

    this->sums.used += diskSize * static_cast<quint64>(copies);
    this->sums.packed += packedSize;
    this->sums.plain += block.type == NType::PLAIN_FILE && block.level == 0 ? plainSize : packedSize;
    return pointer;
}

quint64 NZfsStore::GetEnd() const
{
    return this->end;
}

const NZfsStore::NSums& NZfsStore::GetSums() const
{
    return this->sums;
}

const std::vector<NZfsStore::NRange>& NZfsStore::GetRanges() const
{
    return this->ranges;
}

quint64 NZfsStore::GetCount(const NPointer& pointer)
{
    return qFromLittleEndian<quint64>(pointer.data() + COUNT_PLACE);
}

bool NZfsStore::IsHole(const NPointer& pointer)
{
    return qFromLittleEndian<quint64>(pointer.data() + PROPS_PLACE) == 0;
}

// It is made as if the place for the sum held the offset.
void NZfsStore::AddSum(std::vector<quint8>& data, quint64 offset)
{
    constexpr quint64 MAGIC = 0x0210DA7AB10C7A11;
    constexpr size_t SIZE = 40;
    constexpr size_t WORD = sizeof(quint64);
    quint8* const place = data.data() + data.size() - SIZE;
    std::fill_n(place, SIZE, quint8{ 0 });
    qToLittleEndian(MAGIC, place);
    qToLittleEndian(offset, place + WORD);
    const QByteArray hash = QCryptographicHash::hash(QByteArrayView(data.data(), static_cast<qsizetype>(data.size())), QCryptographicHash::Sha256);
    for(size_t word = 0; word < SIZE / WORD - 1; word++)
    {
        qToLittleEndian(qFromBigEndian<quint64>(hash.constData() + word * WORD), place + (word + 1) * WORD);
    }
}

}
