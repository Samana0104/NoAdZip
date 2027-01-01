#include "NNtfsRecord.h"

#include "NArchiveError.h"
#include "NNtfsIndex.h"

namespace NoAdZip
{

namespace
{

constexpr size_t ALIGNMENT = 8;

[[nodiscard]] size_t Align(size_t size)
{
    return (size + ALIGNMENT - 1) / ALIGNMENT * ALIGNMENT;
}

void AddText(NByteBuilder& out, const QString& text)
{
    for(const QChar letter : text)
    {
        out.AddLe(quint16{ letter.unicode() });
    }
}

}

void NNtfsRecord::AddHeader(NKind kind, const QString& name, size_t size, bool isOutside, size_t nameStart)
{
    this->attributes.AddLe(static_cast<quint32>(kind));
    this->attributes.AddLe(static_cast<quint32>(size));
    this->attributes.AddU8(isOutside ? 1 : 0);
    this->attributes.AddU8(static_cast<quint8>(name.size()));
    this->attributes.AddLe(static_cast<quint16>(nameStart));
    this->attributes.AddLe(quint16{ 0 }); // not packed
    this->attributes.AddLe(this->count++);
}

void NNtfsRecord::AddValue(NKind kind, const QString& name, std::span<const quint8> value)
{
    constexpr size_t HEADER_SIZE = 24;
    const size_t start = Align(HEADER_SIZE + static_cast<size_t>(name.size()) * sizeof(quint16));
    AddHeader(kind, name, Align(start + value.size()), false, HEADER_SIZE);
    this->attributes.AddLe(static_cast<quint32>(value.size()));
    this->attributes.AddLe(static_cast<quint16>(start));
    this->attributes.AddLe(quint16{ kind == NKind::NAME }); // It is also in an index.
    AddText(this->attributes, name);
    this->attributes.Pad(ALIGNMENT);
    this->attributes.AddBytes(value);
    this->attributes.Pad(ALIGNMENT);
    this->nameCount += kind == NKind::NAME ? 1 : 0;
}

void NNtfsRecord::AddStream(NKind kind, const QString& name, const NPlace& place)
{
    // One run: the sizes of both numbers, how many clusters, and the first one
    const std::vector<quint8> count = GetNumber(place.count);
    const std::vector<quint8> start = GetNumber(place.start);
    NByteBuilder runs;
    runs.AddU8(static_cast<quint8>(start.size() << 4 | count.size()));
    runs.AddBytes(count);
    runs.AddBytes(start);
    runs.AddU8(0);
    AddRuns(kind, name, place, place.size, runs.GetBytes());
}

void NNtfsRecord::AddHole(const QString& name, quint64 clusterCount)
{
    const std::vector<quint8> count = GetNumber(clusterCount);
    NByteBuilder runs;
    runs.AddU8(static_cast<quint8>(count.size()));
    runs.AddBytes(count);
    runs.AddU8(0);
    AddRuns(NKind::DATA, name, { clusterCount * CLUSTER_SIZE, 0, clusterCount }, 0, runs.GetBytes());
}

void NNtfsRecord::AddRuns(NKind kind, const QString& name, const NPlace& place, quint64 writtenSize, std::span<const quint8> runs)
{
    constexpr size_t HEADER_SIZE = 64;
    const size_t start = Align(HEADER_SIZE + static_cast<size_t>(name.size()) * sizeof(quint16));
    AddHeader(kind, name, Align(start + runs.size()), true, HEADER_SIZE);
    this->attributes.AddLe(quint64{ 0 });
    this->attributes.AddLe(place.count - 1);
    this->attributes.AddLe(static_cast<quint16>(start));
    this->attributes.AddLe(quint16{ 0 });
    this->attributes.AddLe(quint32{ 0 });
    this->attributes.AddLe(place.count * CLUSTER_SIZE);
    this->attributes.AddLe(place.size);
    this->attributes.AddLe(writtenSize);
    AddText(this->attributes, name);
    this->attributes.Pad(ALIGNMENT);
    this->attributes.AddBytes(runs);
    this->attributes.Pad(ALIGNMENT);
}

// As few bytes as possible. The highest bit would be a sign.
std::vector<quint8> NNtfsRecord::GetNumber(quint64 value)
{
    std::vector<quint8> bytes;
    do
    {
        bytes.push_back(static_cast<quint8>(value));
        value >>= 8;
    } while(value > 0);
    if((bytes.back() & 0x80) != 0)
    {
        bytes.push_back(0);
    }
    return bytes;
}

std::vector<quint8> NNtfsRecord::Finish(quint32 number, quint16 sequence, int flags) const
{
    constexpr quint16 LIST_POSITION = 48; // of the sector ends
    constexpr quint16 LIST_COUNT = 3;
    constexpr quint16 ATTRIBUTES_START = 56;
    constexpr quint32 END = 0xFFFFFFFF;
    constexpr size_t END_SIZE = 8;
    const size_t usedSize = ATTRIBUTES_START + this->attributes.GetBytes().size() + END_SIZE;
    if(usedSize > SIZE)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    NByteBuilder out;
    out.AddBytes(QByteArrayLiteral("FILE"));
    out.AddLe(LIST_POSITION);
    out.AddLe(LIST_COUNT);
    out.AddLe(quint64{ 0 });
    out.AddLe(sequence);
    out.AddLe(this->nameCount);
    out.AddLe(ATTRIBUTES_START);
    out.AddLe(static_cast<quint16>(flags));
    out.AddLe(static_cast<quint32>(usedSize));
    out.AddLe(static_cast<quint32>(SIZE));
    out.AddLe(quint64{ 0 });
    out.AddLe(this->count);
    out.AddLe(quint16{ 0 });
    out.AddLe(number);
    out.Pad(ATTRIBUTES_START);
    out.AddBytes(this->attributes.GetBytes());
    out.AddLe(END);
    std::vector<quint8> record = out.GetBytes();
    record.resize(SIZE);
    NNtfsIndex::ProtectSectors(record, LIST_POSITION);
    return record;
}

}
