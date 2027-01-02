#include "NWwiseSound.h"

#include <QtEndian>

#include "NArchiveError.h"
#include "NByteBuilder.h"
#include "NByteParser.h"
#include "NMemorySource.h"
#include "NPacketSound.h"
#include "NStepDecoder.h"
#include "NVorbisDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 PART_HEAD_SIZE = 8;
constexpr quint64 FIRST_PART = 12;
constexpr qsizetype PLAIN_FORMAT_SIZE = 16;
constexpr qsizetype CODEC_OFFSET = 20;

// Opus has one stream for each pair of speakers, and one for each of the others.
[[nodiscard]] QByteArray MakeOpusHead(unsigned channels, quint32 rate, quint16 skip)
{
    constexpr size_t MAX_CHANNELS = 8;
    constexpr std::array<quint8, MAX_CHANNELS + 1> PAIRS{ 0, 0, 1, 1, 2, 2, 2, 3, 3 };
    static const std::array<std::vector<quint8>, MAX_CHANNELS + 1> PLACES{ { {}, { 0 }, { 0, 1 }, { 0, 2, 1 }, { 0, 1, 2, 3 }, { 0, 4, 1, 2, 3 }, { 0, 4, 1, 2, 3, 5 }, { 0, 4, 1, 2, 3, 5, 6 }, { 0, 6, 1, 2, 3, 4, 5, 7 } } };
    if(channels == 0 || channels > MAX_CHANNELS)
    {
        ThrowUnsupported(QStringLiteral("Opus"));
    }
    NByteBuilder head;
    head.AddBytes(QByteArrayLiteral("OpusHead"));
    head.AddU8(1);
    head.AddU8(static_cast<quint8>(channels));
    head.AddLe(skip);
    head.AddLe(rate);
    head.AddLe(quint16{ 0 }); // the volume
    head.AddU8(channels > 2 ? 1 : 0);
    if(channels > 2)
    {
        head.AddU8(static_cast<quint8>(channels - PAIRS[channels]));
        head.AddU8(PAIRS[channels]);
        head.AddBytes(PLACES[channels]);
    }
    return { reinterpret_cast<const char*>(head.GetBytes().data()), static_cast<qsizetype>(head.GetBytes().size()) };
}

[[nodiscard]] std::span<const quint8> ToSpan(const QByteArray& data)
{
    return { reinterpret_cast<const quint8*>(data.constData()), static_cast<size_t>(data.size()) };
}

}

bool NWwiseSound::IsMatch(const QByteArray& start)
{
    constexpr quint32 WWISE_PLAIN_SIZE = 24; // Other programs use 16, 18, or 40 bytes.
    if(static_cast<size_t>(start.size()) < START_SIZE || !start.startsWith("RIFF") || start.sliced(8, 8) != "WAVEfmt ")
    {
        return false;
    }
    const quint32 formatSize = qFromLittleEndian<quint32>(start.constData() + CODEC_OFFSET - 4);
    const quint16 codec = qFromLittleEndian<quint16>(start.constData() + CODEC_OFFSET);
    const quint16 blockSize = qFromLittleEndian<quint16>(start.constData() + CODEC_OFFSET + PLAIN_FORMAT_SIZE - 4);
    switch(static_cast<NCodec>(codec))
    {
    case NCodec::VORBIS:
        return blockSize == 0;
    case NCodec::OGG:
    case NCodec::OPUS:
        return true;
    case NCodec::LONG_FORMAT:
        return formatSize == WWISE_PLAIN_SIZE;
    case NCodec::SMALL_STEPS:
        return blockSize % NStepDecoder::PART_SIZE == 0 && formatSize == WWISE_PLAIN_SIZE;
    default:
        return false;
    }
}

QString NWwiseSound::GetSuffix(const QByteArray& start)
{
    const quint16 codec = start.size() < CODEC_OFFSET + 2 || !start.startsWith("RIFF") ? quint16{ 0 } : qFromLittleEndian<quint16>(start.constData() + CODEC_OFFSET);
    switch(static_cast<NCodec>(codec))
    {
    case NCodec::VORBIS:
        return QStringLiteral("ogg");
    case NCodec::OGG:
    case NCodec::OPUS:
        return QStringLiteral("opus");
    case NCodec::WHOLE_NUMBERS:
    case NCodec::SMALL_STEPS:
    case NCodec::FLOATS:
    case NCodec::LONG_FORMAT:
        return QStringLiteral("wav");
    }
    return QStringLiteral("wem");
}

NWwiseSound::NWwiseSound(QByteArray data)
    : file(std::move(data))
{
    const quint64 fileSize = static_cast<quint64>(this->file.size());
    std::map<QByteArray, QByteArray> parts;
    for(quint64 pos = FIRST_PART; pos + PART_HEAD_SIZE <= fileSize && this->data.size == 0;)
    {
        const QByteArray name = this->file.sliced(static_cast<qsizetype>(pos), 4);
        const quint64 size = qFromLittleEndian<quint32>(this->file.constData() + pos + 4);
        pos += PART_HEAD_SIZE;
        const quint64 available = std::min(size, fileSize - pos);
        if(name == "data")
        {
            this->data = { pos, available };
        }
        else
        {
            parts.try_emplace(name, this->file.sliced(static_cast<qsizetype>(pos), static_cast<qsizetype>(available)));
        }
        pos += size + size % 2;
    }
    const QByteArray& head = parts["fmt "];
    NByteParser parser(head);
    this->codec = parser.ReadLe16();
    this->channels = parser.ReadLe16();
    this->rate = parser.ReadLe32();
    this->byteRate = parser.ReadLe32();
    this->frameSize = parser.ReadLe16();
    this->bits = parser.ReadLe16();
    if(this->channels == 0 || this->rate == 0)
    {
        ThrowDamaged();
    }
    if(this->codec == static_cast<quint16>(NCodec::VORBIS))
    {
        constexpr qsizetype INNER_OFFSET = 24;
        constexpr qsizetype INNER_SIZE = 42;
        const QByteArray& own = parts["vorb"];
        const bool isInside = own.isEmpty() && head.size() >= INNER_OFFSET + INNER_SIZE;
        ReadVorbis(isInside ? head.sliced(INNER_OFFSET) : own, !isInside && own.size() != INNER_SIZE);
    }
    else if(this->codec == static_cast<quint16>(NCodec::OPUS))
    {
        ReadOpus(head, parts["seek"]);
    }
    else if(this->codec == static_cast<quint16>(NCodec::SMALL_STEPS) && this->frameSize == NStepDecoder::PART_SIZE * this->channels)
    {
        for(quint64 pos = 0; pos + this->frameSize <= this->data.size; pos += this->frameSize)
        {
            this->packets.push_back({ this->data.offset + pos, this->frameSize });
            this->counts.push_back(NStepDecoder::COUNT);
        }
        this->count = this->counts.size() * NStepDecoder::COUNT;
    }
}

// isLong: the older form, whose packets also say their position
void NWwiseSound::ReadVorbis(const QByteArray& head, bool isLong)
{
    constexpr quint64 SETUP_OFFSET = 0x10;
    constexpr quint64 LONG_SETUP_OFFSET = 0x18;
    constexpr quint64 SIZES_OFFSET = 0x28;
    constexpr quint64 LONG_SIZES_OFFSET = 0x30;
    constexpr quint64 LONG_PACKET_HEAD = 6;
    constexpr std::array<quint32, 4> USUAL_PACKETS{ 0x4A, 0x4B, 0x69, 0x70 }; // the version of the packer
    if(static_cast<quint64>(head.size()) < (isLong ? LONG_SIZES_OFFSET : SIZES_OFFSET) + 2)
    {
        ThrowUnsupported(QStringLiteral("Wwise Vorbis")); // The oldest files have another form.
    }
    NByteParser parser(head);
    this->count = parser.ReadLe32();
    const quint32 version = parser.ReadLe32();
    parser.Seek(isLong ? LONG_SETUP_OFFSET : SETUP_OFFSET);
    const quint64 setupOffset = parser.ReadLe32();
    const quint64 firstPacket = parser.ReadLe32();
    parser.Seek(isLong ? LONG_SIZES_OFFSET : SIZES_OFFSET);

    NWwiseVorbis::NOptions options;
    options.head.channels = this->channels;
    options.head.rate = this->rate;
    options.head.byteRate = this->byteRate;
    options.head.shortBits = parser.ReadU8();
    options.head.longBits = parser.ReadU8();
    options.isCut = !isLong && std::ranges::find(USUAL_PACKETS, version) == USUAL_PACKETS.end();

    const quint64 packetHead = isLong ? LONG_PACKET_HEAD : sizeof(quint16);
    const auto readPacket = [this, packetHead](quint64 pos) -> std::optional<NExtent>
    {
        if(pos + packetHead > this->data.size)
        {
            return std::nullopt;
        }
        const quint64 size = qFromLittleEndian<quint16>(this->file.constData() + this->data.offset + pos);
        const quint64 left = this->data.size - pos - packetHead;
        return size <= left ? std::optional(NExtent{ this->data.offset + pos + packetHead, size }) : std::nullopt;
    };
    const std::optional<NExtent> setup = readPacket(setupOffset);
    if(!setup)
    {
        ThrowDamaged();
    }
    this->vorbis = std::make_shared<const NWwiseVorbis>(options, ToSpan(this->file).subspan(setup->offset, setup->size));

    size_t last = 0;
    quint64 pos = firstPacket;
    for(std::optional<NExtent> packet = readPacket(pos); packet; packet = readPacket(pos))
    {
        constexpr size_t PART = 4; // of a block that reaches into the next one
        pos += packetHead + packet->size;
        if(packet->size == 0)
        {
            continue;
        }
        const size_t size = this->vorbis->GetBlockSize(static_cast<quint8>(this->file[static_cast<qsizetype>(packet->offset)]));
        this->counts.push_back(last == 0 ? 0 : static_cast<quint32>((last + size) / PART));
        this->packets.push_back(*packet);
        last = size;
    }
}

void NWwiseSound::ReadOpus(const QByteArray& head, const QByteArray& sizes)
{
    constexpr quint64 COUNT_OFFSET = 0x18;
    NByteParser parser(head);
    parser.Seek(COUNT_OFFSET);
    this->count = parser.ReadLe32();
    parser.Skip(sizeof(quint32)); // the number of packets
    const quint16 skip = parser.ReadLe16();
    this->opusHead = MakeOpusHead(this->channels, this->rate, skip);
    quint64 pos = 0;
    for(NByteParser list(sizes); list.GetLeft() >= sizeof(quint16);)
    {
        const quint64 size = list.ReadLe16();
        if(size == 0 || size > this->data.size - pos)
        {
            break;
        }
        const quint64 offset = this->data.offset + pos;
        const auto* const start = reinterpret_cast<const quint8*>(this->file.constData()) + offset;
        this->packets.push_back({ offset, size });
        this->counts.push_back(NOpusPacket::GetCount(start[0], size < 2 ? quint8{ 0 } : start[1]));
        pos += size;
    }
}

quint64 NWwiseSound::GetSkip() const
{
    const std::optional<NOpusDecoder::NHead> head = NOpusDecoder::NHead::Read(ToSpan(this->opusHead));
    return head ? head->skip : 0;
}

QString NWwiseSound::GetCodec() const
{
    return QStringLiteral("Wwise 0x%1").arg(this->codec, 4, 16, QLatin1Char('0'));
}

QByteArray NWwiseSound::GetPacket(size_t index) const
{
    const NExtent& packet = this->packets[index];
    const std::span<const quint8> bytes = ToSpan(this->file).subspan(packet.offset, packet.size);
    if(!this->vorbis)
    {
        return { reinterpret_cast<const char*>(bytes.data()), static_cast<qsizetype>(bytes.size()) };
    }
    const auto isLong = [this](size_t other)
    {
        const bool isIt = other < this->packets.size() && this->vorbis->IsLong(static_cast<quint8>(this->file[static_cast<qsizetype>(this->packets[other].offset)]));
        return isIt;
    };
    const std::vector<quint8> made = this->vorbis->MakePacket(bytes, index > 0 && isLong(index - 1), isLong(index + 1));
    return { reinterpret_cast<const char*>(made.data()), static_cast<qsizetype>(made.size()) };
}

NSoundFormat NWwiseSound::GetPlainFormat() const
{
    NSoundFormat format;
    format.rate = this->rate;
    format.channels = this->channels;
    format.bits = this->bits;
    format.isFloat = this->codec == static_cast<quint16>(NCodec::FLOATS);
    return format;
}

std::optional<NSound> NWwiseSound::MakeSound() const
{
    if(this->codec == static_cast<quint16>(NCodec::LONG_FORMAT))
    {
        NSound plain;
        plain.format = GetPlainFormat();
        const quint64 size = plain.format.GetFrameSize();
        if(size == 0)
        {
            ThrowDamaged();
        }
        plain.count = this->data.size / size;
        plain.open = [samples = this->file.sliced(static_cast<qsizetype>(this->data.offset), static_cast<qsizetype>(*plain.count * size))]
        {
            NSourcePtr source = std::make_unique<NMemorySource>(samples);
            return source;
        };
        return plain;
    }
    if(this->packets.empty())
    {
        return std::nullopt;
    }
    NPacketSound sound;
    sound.counts = this->counts;
    sound.count = this->count;
    if(this->vorbis)
    {
        const std::shared_ptr<const NVorbisSetup>& setup = this->vorbis->GetSetup();
        sound.format = NVorbisDecoder::GetFormat(*setup);
        sound.makeDecoder = [setup]
        {
            NPacketDecoderPtr decoder = std::make_unique<NVorbisDecoder>(setup);
            return decoder;
        };
        sound.findStart = [](size_t index)
        {
            return index - std::min<size_t>(index, 1);
        };
    }
    else if(!this->opusHead.isEmpty())
    {
        const std::optional<NOpusDecoder::NHead> head = NOpusDecoder::NHead::Read(ToSpan(this->opusHead));
        if(!head)
        {
            ThrowDamaged();
        }
        sound.format.rate = NOpusPacket::RATE;
        sound.format.channels = this->channels;
        sound.skip = head->skip;
        sound.makeDecoder = [head]
        {
            NPacketDecoderPtr decoder = std::make_unique<NOpusDecoder>(*head);
            return decoder;
        };
    }
    else
    {
        sound.format.rate = this->rate;
        sound.format.channels = this->channels;
        sound.makeDecoder = [channels = this->channels]
        {
            NPacketDecoderPtr decoder = std::make_unique<NStepDecoder>(channels, NStepDecoder::PART_SIZE);
            return decoder;
        };
        sound.findStart = [](size_t index)
        {
            return index;
        };
    }
    sound.read = [shared = std::make_shared<const NWwiseSound>(*this)](size_t index)
    {
        const QByteArray packet = shared->GetPacket(index);
        return packet;
    };
    const NSound made = NPacketSound::MakeSound(std::move(sound));
    return made;
}

QByteArray NWwiseSound::MakeFile() const
{
    const QByteArray samples = this->file.sliced(static_cast<qsizetype>(this->data.offset), static_cast<qsizetype>(this->data.size));
    QByteArray made;
    switch(static_cast<NCodec>(this->codec))
    {
    case NCodec::OGG:
        return samples;
    case NCodec::WHOLE_NUMBERS:
    case NCodec::FLOATS:
    case NCodec::LONG_FORMAT:
        made = NSoundFiles::MakeWavHead(GetPlainFormat(), static_cast<quint64>(samples.size())) + samples;
        return made;
    case NCodec::SMALL_STEPS:
    {
        const std::optional<NSound> sound = MakeSound();
        if(!sound)
        {
            return this->file;
        }
        made = NSoundFiles::MakeWav(*sound);
        return made;
    }
    case NCodec::VORBIS:
    case NCodec::OPUS:
        break;
    default:
        return this->file;
    }
    const std::vector<std::vector<quint8>> heads = this->vorbis ? this->vorbis->GetHeads() : std::vector<std::vector<quint8>>{ { this->opusHead.begin(), this->opusHead.end() }, NVorbisHeads::MakeOpusTexts() };
    made = NVorbisHeads::MakeFile(heads, this->counts, GetSkip() + this->count, [this](size_t index)
                                  {
                                      const QByteArray packet = GetPacket(index);
                                      return std::vector<quint8>(packet.begin(), packet.end());
                                  });
    return made;
}

}
