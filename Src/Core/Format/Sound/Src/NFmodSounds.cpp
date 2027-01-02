#include "NFmodSounds.h"

#include <QFile>
#include <QSet>
#include <QtEndian>

#include "NCrc32.h"
#include "NFmodDecoder.h"
#include "NGamePack.h"
#include "NMemorySource.h"
#include "NPacketSound.h"
#include "NStepDecoder.h"
#include "NVorbisHeads.h"
#include "NVorbisSetup.h"
#include "NXzDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 HEAD_SIZE = 60;
constexpr quint64 OLD_HEAD_SIZE = 64;
constexpr quint64 MAX_SOUND_SIZE = 1024ULL * 1024 * 1024;

// The setup packets of all sounds. A file only has the checksum of its packet.
[[nodiscard]] const QHash<quint32, QByteArray>& GetSetups()
{
    static const QHash<quint32, QByteArray> SETUPS = []
    {
        constexpr quint64 MAX_SIZE = 4ULL * 1024 * 1024;
        QHash<quint32, QByteArray> setups;
        QFile resource(QStringLiteral(":/Res/Data/fmod.xz"));
        if(!resource.open(QIODevice::ReadOnly))
        {
            return setups;
        }
        NXzDecoder decoder(std::make_shared<NInputBuffer>(std::make_unique<NMemorySource>(resource.readAll())));
        NByteParser data(NGamePack::ReadAll(decoder, MAX_SIZE));
        std::vector<quint32> sizes(data.ReadLe32());
        std::ranges::generate(sizes, [&data]
                              {
                                  return data.ReadLe32();
                              });
        for(const quint32 size : sizes)
        {
            const QByteArray packet = data.ReadBytes(size);
            setups.insert(NCrc32::Update(0, reinterpret_cast<const quint8*>(packet.constData()), static_cast<size_t>(packet.size())), packet);
        }
        return setups;
    }();
    return SETUPS;
}

[[nodiscard]] std::span<const quint8> ToSpan(const QByteArray& data)
{
    return { reinterpret_cast<const quint8*>(data.constData()), static_cast<size_t>(data.size()) };
}

}

NFmodSounds::NFmodSounds(NFileReaderPtr file, quint64 offset)
    : file(std::move(file))
{
    constexpr quint64 ITEM_SIZE = 8;
    constexpr quint64 HEAD_REST = 32;
    NByteParser head(this->file->ReadBlock(offset, HEAD_SIZE));
    if(head.ReadBytes(4) != MARK)
    {
        ThrowDamaged();
    }
    const quint32 version = head.ReadLe32();
    const quint32 count = head.ReadLe32();
    const quint64 listSize = head.ReadLe32();
    const quint64 namesSize = head.ReadLe32();
    const quint64 dataSize = head.ReadLe32();
    this->codec = static_cast<NCodec>(head.ReadLe32());
    head.Skip(HEAD_REST); // marks, and a checksum
    const quint64 listStart = offset + (version == 0 ? OLD_HEAD_SIZE : HEAD_SIZE);
    const quint64 dataStart = listStart + listSize + namesSize;
    this->end = dataStart + dataSize;
    if(this->end > this->file->GetSize())
    {
        ThrowDamaged();
    }
    NGamePack::CheckCount(count, ITEM_SIZE, listSize);
    NByteParser list(this->file->ReadBlock(listStart, listSize));
    const QByteArray names = this->file->ReadBlock(listStart + listSize, namesSize);
    for(quint32 index = 0; index < count; index++)
    {
        NSoundItem item;
        ReadItem(list, item);
        if(item.data.offset > dataSize)
        {
            ThrowDamaged();
        }
        item.data.offset += dataStart;
        if(!this->items.empty())
        {
            NExtent& last = this->items.back().data;
            last.size = item.data.offset - std::min(item.data.offset, last.offset);
        }
        item.data.size = this->end - item.data.offset;
        if(!names.isEmpty())
        {
            NByteParser places(names);
            places.Seek(index * sizeof(quint32));
            const quint32 place = places.ReadLe32();
            places.Seek(place);
            item.name = QString::fromUtf8(places.ReadCString());
        }
        this->items.push_back(std::move(item));
    }
}

void NFmodSounds::ReadItem(NByteParser& parser, NSoundItem& item) const
{
    enum class NExtra : quint32
    {
        CHANNELS = 1,
        RATE = 2,
        VORBIS = 11,
        LAYERS = 15
    };
    constexpr std::array<quint32, 11> RATES{ 4000, 8000, 11000, 11025, 16000, 22050, 24000, 32000, 44100, 48000, 96000 };
    constexpr std::array<unsigned, 4> CHANNELS{ 1, 2, 6, 8 };
    constexpr quint64 UNIT = 32; // of the offsets
    const quint64 fields = parser.ReadLe64();
    bool hasMore = (fields & 1) != 0;
    const size_t rate = fields >> 1 & 0xF;
    item.rate = rate < RATES.size() ? RATES[rate] : 0;
    item.channels = CHANNELS[fields >> 5 & 3];
    item.data.offset = (fields >> 7 & 0x7FFFFFF) * UNIT;
    item.count = fields >> 34;
    while(hasMore)
    {
        const quint32 extra = parser.ReadLe32();
        hasMore = (extra & 1) != 0;
        NByteParser data(parser.ReadBytes(extra >> 1 & 0xFFFFFF));
        switch(static_cast<NExtra>(extra >> 25))
        {
        case NExtra::CHANNELS:
            item.channels = data.ReadU8();
            break;
        case NExtra::RATE:
            item.rate = data.ReadLe32();
            break;
        case NExtra::VORBIS:
            item.setup = data.ReadLe32();
            break;
        default:
            break;
        }
    }
    if(item.channels == 0 || item.rate == 0)
    {
        ThrowDamaged();
    }
}

quint64 NFmodSounds::GetEnd() const
{
    return this->end;
}

size_t NFmodSounds::GetCount() const
{
    return this->items.size();
}

QString NFmodSounds::GetSuffix() const
{
    switch(this->codec)
    {
    case NCodec::PCM8:
    case NCodec::PCM16:
    case NCodec::PCM24:
    case NCodec::PCM32:
    case NCodec::FLOATS:
    case NCodec::SMALL_STEPS:
    case NCodec::FADPCM:
        return QStringLiteral("wav");
    case NCodec::MPEG:
        return QStringLiteral("mp3");
    case NCodec::VORBIS:
        return QStringLiteral("ogg");
    // The sound chips of consoles, which only get their name
    case NCodec::GAMECUBE:
        return QStringLiteral("dsp.bin");
    case NCodec::PLAYSTATION:
        return QStringLiteral("vag.bin");
    case NCodec::VITA:
        return QStringLiteral("hevag.bin");
    case NCodec::XMA:
        return QStringLiteral("xma.bin");
    case NCodec::CELT:
        return QStringLiteral("celt.bin");
    case NCodec::ATRAC9:
        return QStringLiteral("at9.bin");
    case NCodec::XWMA:
        return QStringLiteral("xwma.bin");
    case NCodec::OPUS:
        return QStringLiteral("opus.bin");
    }
    return QStringLiteral("bin");
}

void NFmodSounds::Add(NPackedReader& reader, const std::shared_ptr<const NFmodSounds>& sounds, const QString& folder)
{
    const QString suffix = sounds->GetSuffix();
    const bool isStored = suffix == QLatin1StringView("mp3") || suffix.endsWith(QLatin1StringView("bin"));
    QSet<QString> used;
    for(size_t index = 0; index < sounds->items.size(); index++)
    {
        const NSoundItem& item = sounds->items[index];
        QString name = item.name.isEmpty() ? QStringLiteral("%1").arg(index, 4, 10, QLatin1Char('0')) : NGamePack::CleanPath(item.name);
        if(used.contains(name))
        {
            name += QStringLiteral(" (%1)").arg(index);
        }
        used.insert(name);
        const QString path = folder + name + QLatin1Char('.') + suffix;
        if(isStored)
        {
            NGamePack::AddStored(reader, sounds->file, path, item.data);
            continue;
        }
        NGamePack::AddMade(reader, path, NArchiveEntry::UNKNOWN_SIZE, [sounds, index]
                           {
                               const QByteArray made = sounds->MakeFile(index);
                               return made;
                           });
    }
}

QByteArray NFmodSounds::MakeFile(size_t index) const
{
    constexpr unsigned BYTE_BITS = 8;
    const NSoundItem& item = this->items.at(index);
    if(item.data.size > MAX_SOUND_SIZE)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    QByteArray made;
    switch(this->codec)
    {
    case NCodec::VORBIS:
        made = MakeVorbis(item);
        break;
    case NCodec::SMALL_STEPS:
    case NCodec::FADPCM:
        made = MakeSteps(item);
        break;
    case NCodec::PCM8:
    case NCodec::PCM16:
    case NCodec::PCM24:
    case NCodec::PCM32:
    case NCodec::FLOATS:
    {
        NSoundFormat format;
        format.rate = item.rate;
        format.channels = item.channels;
        format.isFloat = this->codec == NCodec::FLOATS;
        format.bits = format.isFloat ? 32 : static_cast<unsigned>(this->codec) * BYTE_BITS;
        const quint64 size = std::min(item.count * format.GetFrameSize(), item.data.size);
        made = NSoundFiles::MakeWavHead(format, size) + this->file->ReadBlock(item.data.offset, size);
        break;
    }
    default:
        made = this->file->ReadBlock(item.data.offset, item.data.size);
        break;
    }
    return made;
}

QByteArray NFmodSounds::MakeVorbis(const NSoundItem& item) const
{
    constexpr size_t PART = 4; // of a block that reaches into the next one
    const QByteArray setupPacket = GetSetups().value(item.setup);
    if(setupPacket.isEmpty())
    {
        ThrowUnsupported(QStringLiteral("FMOD Vorbis 0x%1").arg(item.setup, 8, 16, QLatin1Char('0')));
    }
    NVorbisHeads::NOptions options;
    options.channels = item.channels;
    options.rate = item.rate;
    options.shortBits = 8;
    options.longBits = 11;
    const std::vector<std::vector<quint8>> heads{ NVorbisHeads::MakeHead(options), NVorbisHeads::MakeTexts(), { setupPacket.begin(), setupPacket.end() } };
    const std::shared_ptr<const NVorbisSetup> setup = NVorbisSetup::Read(heads.front(), heads.back());

    const QByteArray data = this->file->ReadBlock(item.data.offset, item.data.size);
    const std::span<const quint8> bytes = ToSpan(data);
    std::vector<std::span<const quint8>> packets;
    std::vector<quint32> counts;
    size_t last = 0;
    for(size_t pos = 0; pos + sizeof(quint16) < bytes.size();)
    {
        const size_t size = qFromLittleEndian<quint16>(bytes.data() + pos);
        pos += sizeof(quint16);
        if(size == 0 || size > bytes.size() - pos)
        {
            break; // zeros behind the sound
        }
        packets.push_back(bytes.subspan(pos, size));
        const size_t blockSize = setup->GetBlockSize(bytes[pos]).value_or(0);
        counts.push_back(last == 0 || blockSize == 0 ? 0 : static_cast<quint32>((last + blockSize) / PART));
        last = blockSize == 0 ? last : blockSize;
        pos += size;
    }
    const QByteArray made = NVorbisHeads::MakeFile(heads, counts, item.count, [&packets](size_t index)
                                                   {
                                                       return std::vector<quint8>(packets[index].begin(), packets[index].end());
                                                   });
    return made;
}

// Codecs with small blocks of the same size
QByteArray NFmodSounds::MakeSteps(const NSoundItem& item) const
{
    const bool isOwn = this->codec == NCodec::FADPCM;
    const size_t blockSize = (isOwn ? NFmodDecoder::PART_SIZE : NStepDecoder::PART_SIZE) * item.channels;
    const QByteArray data = this->file->ReadBlock(item.data.offset, item.data.size);
    NPacketSound packed;
    packed.format.rate = item.rate;
    packed.format.channels = item.channels;
    packed.counts.assign(static_cast<size_t>(data.size()) / blockSize, isOwn ? NFmodDecoder::COUNT : NStepDecoder::COUNT);
    packed.count = item.count;
    packed.makeDecoder = [isOwn, channels = item.channels]
    {
        constexpr size_t STEP_RUN = 4; // bytes of a channel that stay together
        NPacketDecoderPtr decoder;
        if(isOwn)
        {
            decoder = std::make_unique<NFmodDecoder>(channels);
        }
        else
        {
            decoder = std::make_unique<NStepDecoder>(channels, STEP_RUN);
        }
        return decoder;
    };
    packed.read = [data, blockSize](size_t index)
    {
        const QByteArray packet = data.sliced(static_cast<qsizetype>(index * blockSize), static_cast<qsizetype>(blockSize));
        return packet;
    };
    packed.findStart = [](size_t index)
    {
        return index;
    };
    const NSound sound = NPacketSound::MakeSound(std::move(packed));
    const QByteArray made = NSoundFiles::MakeWav(sound);
    return made;
}

}
