#include "NTtaFormat.h"

#include <QtEndian>

#include "NByteParser.h"
#include "NCrc32.h"
#include "NFuzzMode.h"
#include "NGamePack.h"
#include "NTtaBlock.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 HEAD_SIZE = 22;
constexpr quint64 CRC_SIZE = 4;

[[nodiscard]] quint32 GetCrc(QByteArrayView data)
{
    const quint32 crc = NCrc32::Update(0, reinterpret_cast<const quint8*>(data.data()), static_cast<size_t>(data.size()));
    return crc;
}

// Drops the checksum at the end.
void CheckCrc(QByteArray& data)
{
    const qsizetype size = data.size() - static_cast<qsizetype>(CRC_SIZE);
    if(size < 0)
    {
        ThrowDamaged();
    }
    if(GetCrc(QByteArrayView(data).first(size)) != qFromLittleEndian<quint32>(data.constData() + size) && !IS_FUZZING)
    {
        throw NArchiveError(NArchiveErrorKind::CHECKSUM);
    }
    data.truncate(size);
}

}

QStringList NTtaFormat::GetSuffixes() const
{
    return { QStringLiteral("tta") };
}

bool NTtaFormat::IsMatch(const NFileReader& file) const
{
    NSoundTags tags;
    const quint64 start = file.Peek(0, 3) == "ID3" ? tags.ReadStart(file) : 0;
    const bool isMatch = file.Peek(start, CRC_SIZE) == "TTA1";
    return isMatch;
}

NAudioContent NTtaFormat::ReadContent(const NFileReaderPtr& file) const
{
    constexpr quint16 ENCRYPTED = 2;
    constexpr quint32 MAX_RATE = 1'000'000;
    constexpr quint32 MAX_SAMPLE_BITS = 32;
    NAudioContent content;
    quint64 pos = content.tags.ReadStart(*file);
    static_cast<void>(content.tags.ReadEnd(*file));
    QByteArray head = file->ReadBlock(pos, HEAD_SIZE);
    pos += HEAD_SIZE;
    CheckCrc(head);
    NByteParser parser(head);
    parser.Skip(4);
    const quint16 kind = parser.ReadLe16();
    NSoundFormat format;
    format.channels = parser.ReadLe16();
    format.bits = parser.ReadLe16();
    format.rate = parser.ReadLe32();
    const quint32 count = parser.ReadLe32();
    if(kind == 0 || kind > ENCRYPTED || format.channels == 0 || format.channels > NTtaBlock::MAX_CHANNELS || format.bits == 0 || format.bits > MAX_SAMPLE_BITS || format.rate == 0 || format.rate > MAX_RATE)
    {
        ThrowUnsupported(QStringLiteral("TTA"));
    }
    format.bits = format.GetSampleSize() * 8;
    const NTtaBlock::NKey key = kind == ENCRYPTED ? NTtaBlock::MakeKey(file->GetPassword().toUtf8()) : NTtaBlock::NKey{};

    const quint32 frameCount = static_cast<quint32>(quint64{ format.rate } * 256 / 245); // samples in a frame
    if(frameCount == 0)
    {
        ThrowDamaged();
    }
    const quint64 blockCount = (quint64{ count } + frameCount - 1) / frameCount;
    NGamePack::CheckCount(blockCount, CRC_SIZE, file->GetSize() - pos);
    QByteArray table = file->ReadBlock(pos, (blockCount + 1) * CRC_SIZE);
    pos += static_cast<quint64>(table.size());
    CheckCrc(table);
    NByteParser sizes(table);
    std::vector<NExtent> blocks;
    std::vector<quint32> counts;
    for(quint64 index = 0; index < blockCount; index++)
    {
        blocks.push_back({ pos, sizes.ReadLe32() });
        counts.push_back(index + 1 < blockCount ? frameCount : static_cast<quint32>(count - index * frameCount));
        pos += blocks.back().size;
    }
    content.sound = NSound{ format, count, [file, format, key, blocks, counts]
                            {
                                NSourcePtr source = NSoundFiles::OpenBlocks(format, counts, [file, format, key, blocks, counts](size_t index, NSampleSource::NSamples& out)
                                                                            {
                                                                                QByteArray packed = file->ReadBlock(blocks[index].offset, blocks[index].size);
                                                                                CheckCrc(packed);
                                                                                NTtaBlock::Unpack(packed, format, key, counts[index], out);
                                                                            });
                                return source;
                            },
                            0,
                            {},
                            {} };
    return content;
}

}
