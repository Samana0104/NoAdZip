#include "NAdxFormat.h"

#include <QtEndian>

#include "NAdxDecoder.h"
#include "NArchiveError.h"
#include "NByteParser.h"
#include "NPacketSound.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 HEAD_SIZE = 20;
constexpr quint16 MARK = 0x8000;
constexpr quint64 DATA_BASE = 4;            // what the place of the sound counts from
constexpr QByteArrayView OWNER{ "(c)CRI" }; // stands in front of the sound

}

QStringList NAdxFormat::GetSuffixes() const
{
    return { QStringLiteral("adx") };
}

bool NAdxFormat::IsMatch(const NFileReader& file) const
{
    const QByteArray start = file.Peek(0, DATA_BASE);
    if(static_cast<quint64>(start.size()) < DATA_BASE || qFromBigEndian<quint16>(start.constData()) != MARK)
    {
        return false;
    }
    const quint64 data = qFromBigEndian<quint16>(start.constData() + sizeof(quint16)) + DATA_BASE;
    const quint64 ownerSize = static_cast<quint64>(OWNER.size());
    const bool isMatch = data >= HEAD_SIZE + ownerSize && file.Peek(data - ownerSize, static_cast<size_t>(ownerSize)) == OWNER;
    return isMatch;
}

NAudioContent NAdxFormat::ReadContent(const NFileReaderPtr& file) const
{
    constexpr quint8 STEP_BITS = 4;
    constexpr quint8 OLD_VERSION = 3;
    constexpr quint8 LAST_KIND = 4;
    constexpr quint8 ENCRYPTED = 8; // and 9
    NByteParser head(file->ReadBlock(0, HEAD_SIZE));
    head.Skip(sizeof(quint16));
    const quint64 start = head.ReadBe16() + DATA_BASE;
    const quint8 kind = head.ReadU8();
    NAdxDecoder::NOptions options;
    options.partSize = head.ReadU8();
    const quint8 bits = head.ReadU8();
    options.channels = head.ReadU8();
    options.rate = head.ReadBe32();
    const quint32 count = head.ReadBe32();
    options.cutoff = head.ReadBe16();
    options.isOld = head.ReadU8() == OLD_VERSION;
    const quint8 cipher = head.ReadU8();

    NAudioContent content;
    content.codec = QStringLiteral("ADX 0x%1").arg(kind, 2, 16, QLatin1Char('0'));
    if(kind < static_cast<quint8>(NAdxDecoder::NKind::FIXED) || kind > LAST_KIND || bits != STEP_BITS)
    {
        return content; // AHX, which is a kind of MPEG
    }
    if(cipher >= ENCRYPTED)
    {
        content.codec = QStringLiteral("ADX 0x%1").arg(cipher, 2, 16, QLatin1Char('0'));
        return content;
    }
    if(options.channels == 0 || options.rate == 0 || options.partSize <= NAdxDecoder::HEAD_SIZE)
    {
        ThrowDamaged();
    }
    options.kind = static_cast<NAdxDecoder::NKind>(kind);
    const quint64 blockSize = options.partSize * options.channels;
    const quint32 blockCount = NAdxDecoder::GetCount(options.partSize);
    const quint64 available = (file->GetSize() - std::min(start, file->GetSize())) / blockSize;
    const quint64 blocks = std::min<quint64>((quint64{ count } + blockCount - 1) / blockCount, available);

    NPacketSound packed;
    packed.format.rate = options.rate;
    packed.format.channels = options.channels;
    packed.counts.assign(static_cast<size_t>(blocks), blockCount);
    packed.count = count;
    packed.makeDecoder = [options]
    {
        NPacketDecoderPtr decoder = std::make_unique<NAdxDecoder>(options);
        return decoder;
    };
    packed.read = [file, start, blockSize](size_t index)
    {
        const QByteArray packet = file->ReadBlock(start + index * blockSize, blockSize);
        return packet;
    };
    content.sound = NPacketSound::MakeSound(std::move(packed));
    return content;
}

}
