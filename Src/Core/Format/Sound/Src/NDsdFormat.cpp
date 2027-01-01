#include "NDsdFormat.h"

#include "NByteParser.h"
#include "NFileSource.h"
#include "NGamePack.h"
#include "NNameDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 PART_HEAD_SIZE = 12;
constexpr quint64 FILE_HEAD_SIZE = 16;
constexpr quint64 MAX_PART_SIZE = 64ULL * 1024 * 1024; // of everything that is not sound

// The parts of a DFF file have a name of four letters and a size of 64 bits.
class NDffParser final
{
public:
    NDffParser(const NFileReader& file, NAudioContent& content)
        : file(&file)
        , content(&content)
    {
    }

    void Parse()
    {
        ReadParts({ FILE_HEAD_SIZE, this->file->GetSize() - std::min(FILE_HEAD_SIZE, this->file->GetSize()) }, true);
        if(!this->hasData || this->sound.rate == 0 || this->sound.channels == 0)
        {
            ThrowDamaged();
        }
    }

    NDsdSound sound;
    NExtent data;                // if the sound is not packed
    std::vector<NExtent> frames; // if it is
    bool isPacked = false;

private:
    void ReadParts(const NExtent& list, bool isTop)
    {
        quint64 pos = list.offset;
        const quint64 end = list.offset + list.size;
        while(end - pos >= PART_HEAD_SIZE)
        {
            NByteParser head(this->file->ReadBlock(pos, PART_HEAD_SIZE));
            const QByteArray name = head.ReadBytes(4);
            const quint64 size = head.ReadBe64();
            pos += PART_HEAD_SIZE;
            const NExtent part{ pos, std::min(size, end - pos) };
            if(isTop && name == "DSD ")
            {
                this->data = part;
                this->hasData = true;
            }
            else if(isTop && name == "DST ")
            {
                this->isPacked = true;
                this->hasData = true;
                ReadFrames(part);
            }
            else if(isTop && name == "PROP" && part.size > 4)
            {
                ReadParts({ part.offset + 4, part.size - 4 }, false);
            }
            else if(isTop && name == "DIIN")
            {
                ReadParts(part, false);
            }
            else if(part.size <= MAX_PART_SIZE)
            {
                ReadPart(name, this->file->ReadBlock(part.offset, part.size));
            }
            pos += part.size;
            pos += std::min(part.size % 2, end - pos);
        }
    }

    void ReadPart(const QByteArray& name, const QByteArray& part)
    {
        NByteParser parser(part);
        if(name == "FS  ")
        {
            this->sound.rate = parser.ReadBe32();
        }
        else if(name == "CHNL")
        {
            this->sound.channels = parser.ReadBe16();
        }
        else if(name == "MARK")
        {
            ReadMark(parser);
        }
        else if(name == "DIAR" || name == "DITI")
        {
            const quint32 size = parser.ReadBe32();
            const QByteArray text = parser.ReadBytes(std::min<quint64>(size, parser.GetLeft()));
            this->content->tags.Add(name == "DIAR" ? QStringLiteral("ARTIST") : QStringLiteral("TITLE"), NNameDecoder::Decode(text));
        }
        else if(name == "ID3 ")
        {
            this->content->tags.ReadId3(part);
        }
    }

    void ReadMark(NByteParser& parser)
    {
        constexpr quint16 TRACK_START = 0;
        constexpr quint64 CHANNEL_SIZE = 4; // which channel it belongs to
        constexpr quint64 MINUTE = 60;
        constexpr size_t MAX_TRACKS = 1000;
        const quint64 hours = parser.ReadBe16();
        const quint64 minutes = parser.ReadU8();
        const quint64 seconds = parser.ReadU8() + (hours * MINUTE + minutes) * MINUTE;
        const quint64 samples = parser.ReadBe32();
        const qint32 offset = static_cast<qint32>(parser.ReadBe32());
        const quint16 kind = parser.ReadBe16();
        parser.Skip(CHANNEL_SIZE);
        const quint32 size = parser.ReadBe32();
        const QString title = NNameDecoder::Decode(parser.ReadBytes(std::min<quint64>(size, parser.GetLeft())));
        const qint64 position = static_cast<qint64>(seconds * this->sound.rate + samples) + offset;
        if(kind == TRACK_START && this->content->tracks.size() < MAX_TRACKS)
        {
            this->content->tracks.push_back({ static_cast<int>(this->content->tracks.size()) + 1, title, static_cast<quint64>(std::max<qint64>(position, 0)) / 8 });
        }
    }

    void ReadFrames(const NExtent& list)
    {
        quint64 pos = list.offset;
        const quint64 end = list.offset + list.size;
        while(end - pos >= PART_HEAD_SIZE)
        {
            NByteParser head(this->file->ReadBlock(pos, PART_HEAD_SIZE));
            const QByteArray name = head.ReadBytes(4);
            const quint64 size = head.ReadBe64();
            pos += PART_HEAD_SIZE;
            if(size > end - pos)
            {
                break;
            }
            if(name == "DSTF")
            {
                this->frames.push_back({ pos, size });
            }
            pos += size;
            pos += std::min(size % 2, end - pos);
        }
    }

    const NFileReader* file;
    NAudioContent* content;
    bool hasData = false;
};

[[nodiscard]] NAudioContent ReadDff(const NFileReaderPtr& file)
{
    NAudioContent content;
    NDffParser parser(*file, content);
    parser.Parse();
    NDsdSound sound = parser.sound;
    if(sound.GetFrameCount() == 0 || sound.channels > NDsdFile::MAX_CHANNELS)
    {
        ThrowUnsupported(QStringLiteral("DFF"));
    }
    if(parser.isPacked)
    {
        const NDsdSound settings = sound;
        const size_t frameCount = sound.GetFrameCount();
        sound.count = parser.frames.size() * frameCount;
        const auto frames = std::make_shared<const std::vector<NExtent>>(std::move(parser.frames));
        sound.open = [file, settings, frames, frameCount](quint64 start)
        {
            const auto next = [file, frames, index = static_cast<size_t>(start / frameCount)]() mutable
            {
                QByteArray frame;
                if(index < frames->size())
                {
                    constexpr quint64 MAX_FRAME_SIZE = 1024 * 1024;
                    const NExtent& place = (*frames)[index++];
                    if(place.size == 0 || place.size > MAX_FRAME_SIZE)
                    {
                        ThrowDamaged();
                    }
                    frame = file->ReadBlock(place.offset, place.size);
                }
                return frame;
            };
            NSourcePtr source = NDsdFile::OpenDst(settings, next);
            source->Skip(start % frameCount * settings.channels);
            return source;
        };
    }
    else
    {
        sound.count = parser.data.size / sound.channels;
        sound.open = [file, data = parser.data, channels = sound.channels](quint64 start)
        {
            const quint64 skipped = start * channels;
            NSourcePtr source = std::make_unique<NFileSource>(file, data.offset + skipped, data.size - skipped);
            return source;
        };
    }
    content.dsd = std::move(sound);
    return content;
}

// Blocks of one channel in turn, with the first bit at the bottom
class NDsfSource final : public NByteSource
{
public:
    NDsfSource(NFileReaderPtr file, quint64 offset, unsigned channels, quint32 blockSize)
        : file(std::move(file))
        , offset(offset)
        , channels(channels)
        , blockSize(blockSize)
    {
    }

    [[nodiscard]] size_t Read(quint8* out, size_t size) override
    {
        if(this->position == this->mixed.size())
        {
            const QByteArray stored = this->file->Peek(this->offset, size_t{ this->blockSize } * this->channels);
            const size_t blockSize = static_cast<size_t>(stored.size()) / this->channels;
            this->offset += static_cast<quint64>(stored.size());
            this->mixed.resize(blockSize * this->channels);
            this->position = 0;
            for(size_t index = 0; index < this->mixed.size(); index++)
            {
                this->mixed[index] = NDsdFile::Reverse(static_cast<quint8>(stored.at(static_cast<qsizetype>(index % this->channels * blockSize + index / this->channels))));
            }
        }
        const size_t count = std::min(size, this->mixed.size() - this->position);
        std::copy_n(this->mixed.begin() + static_cast<ptrdiff_t>(this->position), count, out);
        this->position += count;
        return count;
    }

private:
    NFileReaderPtr file;
    quint64 offset;
    unsigned channels;
    quint32 blockSize;
    std::vector<quint8> mixed;
    size_t position = 0;
};

[[nodiscard]] NAudioContent ReadDsf(const NFileReaderPtr& file)
{
    constexpr quint64 HEAD_SIZE = 28 + 52 + 12;
    constexpr quint64 MAGIC_SIZE = 4;
    constexpr quint32 MAX_BLOCK_SIZE = 1024 * 1024;
    NAudioContent content;
    content.codec = QStringLiteral("DSD");
    NByteParser parser(file->ReadBlock(0, HEAD_SIZE));
    parser.Skip(MAGIC_SIZE + 2 * sizeof(quint64)); // the sizes of this part and the file
    const quint64 tagStart = parser.ReadLe64();
    parser.Skip(MAGIC_SIZE + sizeof(quint64) + 3 * sizeof(quint32)); // the version, how it is packed, and which channels there are
    NDsdSound sound;
    sound.channels = parser.ReadLe32();
    sound.rate = parser.ReadLe32();
    const quint32 bits = parser.ReadLe32();
    const quint64 count = parser.ReadLe64() / 8;
    const quint32 blockSize = parser.ReadLe32();
    if(sound.channels == 0 || blockSize == 0 || blockSize > MAX_BLOCK_SIZE)
    {
        ThrowDamaged();
    }
    if(tagStart >= HEAD_SIZE && tagStart < file->GetSize() && file->GetSize() - tagStart <= NSoundTags::MAX_SIZE)
    {
        content.tags.ReadId3(file->ReadBlock(tagStart, file->GetSize() - tagStart));
    }
    if(bits == 1 && sound.channels <= NDsdFile::MAX_CHANNELS)
    {
        sound.count = std::min(count, (file->GetSize() - HEAD_SIZE) / sound.channels);
        sound.open = [file, channels = sound.channels, blockSize](quint64 start)
        {
            NSourcePtr source = std::make_unique<NDsfSource>(file, HEAD_SIZE + start / blockSize * blockSize * channels, channels, blockSize);
            source->Skip(start % blockSize * channels);
            return source;
        };
        content.dsd = std::move(sound);
    }
    return content;
}

}

QStringList NDsdFormat::GetSuffixes() const
{
    return { QStringLiteral("dsf"), QStringLiteral("dff") };
}

bool NDsdFormat::IsMatch(const NFileReader& file) const
{
    constexpr quint64 KIND_OFFSET = 12;
    const bool isMatch = file.Peek(0, 5) == QByteArray("DSD \x1C", 5) || (file.Peek(0, 4) == "FRM8" && file.Peek(KIND_OFFSET, 4) == "DSD ");
    return isMatch;
}

NAudioContent NDsdFormat::ReadContent(const NFileReaderPtr& file) const
{
    const bool isDsf = file->Peek(0, 4) == "DSD ";
    NAudioContent content = isDsf ? ReadDsf(file) : ReadDff(file);
    return content;
}

}
