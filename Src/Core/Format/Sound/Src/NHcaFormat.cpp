#include "NHcaFormat.h"

#include <QtEndian>

#include "NArchiveError.h"
#include "NHcaCipher.h"
#include "NPacketSound.h"

namespace NoAdZip
{

namespace
{

constexpr size_t START_SIZE = 8;

}

QStringList NHcaFormat::GetSuffixes() const
{
    return { QStringLiteral("hca") };
}

bool NHcaFormat::IsMatch(const NFileReader& file) const
{
    const size_t size = NHcaHead::GetSize(file.Peek(0, START_SIZE));
    return size > 0 && size <= file.GetSize();
}

NHcaDecoder::NCipherTable NHcaFormat::FindCipher(const NFileReader& file, const NHcaHead& head, quint16 packKey)
{
    constexpr quint32 TRIES = 8; // The first frames are often silent, which works with every key.
    static const QString KEY_NAME = QStringLiteral("cri");
    if(head.cipher != NHcaHead::CIPHER_KEY)
    {
        return head.cipher == 0 ? NHcaCipher::MakePlain() : NHcaCipher::MakeFixed();
    }
    for(const QByteArray& key : file.GetKeys(KEY_NAME, sizeof(quint64)))
    {
        const quint64 number = qFromBigEndian<quint64>(key.constData());
        const NHcaDecoder::NCipherTable table = NHcaCipher::Make(NHcaCipher::MixKey(number, packKey));
        bool isRight = true;
        for(quint32 index = 0; index < TRIES && isRight; index++)
        {
            const quint32 frame = static_cast<quint32>(quint64{ head.frames } * index / TRIES);
            const QByteArray packet = file.ReadBlock(head.size + quint64{ frame } * head.frameSize, head.frameSize);
            isRight = NHcaDecoder::IsRight(head, table, { reinterpret_cast<const quint8*>(packet.constData()), static_cast<size_t>(packet.size()) });
        }
        if(isRight)
        {
            return table;
        }
    }
    ThrowWrongKey(KEY_NAME);
}

NAudioContent NHcaFormat::ReadContent(const NFileReaderPtr& file) const
{
    const QByteArray start = file->Peek(0, START_SIZE);
    const std::optional<NHcaHead> found = NHcaHead::Read(file->ReadBlock(0, NHcaHead::GetSize(start)));
    if(!found)
    {
        ThrowDamaged();
    }
    const NHcaHead& head = *found;
    const quint64 available = (file->GetSize() - head.size) / head.frameSize;
    const quint32 frames = static_cast<quint32>(std::min<quint64>(head.frames, available));
    const NHcaDecoder::NCipherTable cipher = FindCipher(*file, head, 0);

    NPacketSound packed;
    packed.format.rate = head.rate;
    packed.format.channels = head.channels;
    packed.counts.assign(frames, NHcaHead::FRAME_COUNT);
    const quint64 total = quint64{ head.frames } * NHcaHead::FRAME_COUNT;
    const quint64 outside = quint64{ head.skip } + head.padding;
    packed.skip = head.skip;
    packed.count = total - std::min(total, outside);
    packed.makeDecoder = [head, cipher]
    {
        NPacketDecoderPtr decoder = std::make_unique<NHcaDecoder>(head, cipher);
        return decoder;
    };
    packed.read = [file, head](size_t index)
    {
        const QByteArray packet = file->ReadBlock(head.size + quint64{ index } * head.frameSize, head.frameSize);
        return packet;
    };
    if(head.minSteps > 0) // Otherwise, the noise depends on all frames in front of it.
    {
        packed.findStart = [](size_t index)
        {
            return index - std::min<size_t>(index, 1);
        };
    }
    NAudioContent content;
    content.codec = QStringLiteral("HCA");
    content.sound = NPacketSound::MakeSound(std::move(packed));
    return content;
}

}
