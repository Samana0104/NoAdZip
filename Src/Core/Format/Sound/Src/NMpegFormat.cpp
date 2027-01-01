#include "NMpegFormat.h"

#include <QFileInfo>
#include <QtEndian>

#include "NMpegDecoder.h"
#include "NPacketSound.h"

namespace NoAdZip
{

namespace
{

// Finds the frames of a file. Anything between them is left out.
class NFrameFinder final
{
public:
    struct NFrame
    {
        quint64 offset = 0;
        quint32 size = 0;
        quint16 borrowed = 0;  // bytes of earlier frames that it uses
        quint16 soundSize = 0; // bytes that later frames can use
    };

    NFrameFinder(const NFileReader& file, quint64 start, quint64 end)
        : file(&file)
        , position(start)
        , end(end)
    {
    }

    // Returns false at the end of the sound.
    bool Next(NMpegHead& head, NFrame& frame)
    {
        while(this->position + NMpegHead::SIZE <= this->end)
        {
            const std::optional<NMpegHead> found = ReadHead(this->position);
            const quint64 next = found ? this->position + found->GetFrameSize() : 0;
            // Three ones in a row are often something else, so the next frame has to be there when the last one was not.
            const bool isNext = found && this->stream && found->IsSameStream(*this->stream) && this->position == this->expected;
            const std::optional<NMpegHead> follower = found && !isNext && next <= this->end ? ReadHead(next) : std::nullopt;
            const bool isStart = follower && follower->IsSameStream(*found) && (!this->stream || found->IsSameStream(*this->stream));
            if(isNext || isStart)
            {
                head = *found; // The last frame can be cut.
                frame = ReadFrame(*found);
                this->stream = found;
                this->position = next;
                this->expected = next;
                return true;
            }
            this->position++;
        }
        return false;
    }

private:
    [[nodiscard]] std::span<const quint8> Peek(quint64 offset, size_t size)
    {
        constexpr size_t BUFFER_SIZE = 1024 * 1024;
        if(offset < this->bufferStart || offset + size > this->bufferStart + static_cast<quint64>(this->buffer.size()))
        {
            this->buffer = this->file->Peek(offset, static_cast<size_t>(std::min<quint64>(BUFFER_SIZE, this->end - std::min(this->end, offset))));
            this->bufferStart = offset;
        }
        const size_t place = static_cast<size_t>(offset - this->bufferStart);
        const std::span<const quint8> data(reinterpret_cast<const quint8*>(this->buffer.constData()), static_cast<size_t>(this->buffer.size()));
        return data.subspan(place, std::min(size, data.size() - place));
    }

    [[nodiscard]] std::optional<NMpegHead> ReadHead(quint64 offset)
    {
        const std::optional<NMpegHead> head = NMpegHead::Read(Peek(offset, NMpegHead::SIZE));
        return head;
    }

    [[nodiscard]] NFrame ReadFrame(const NMpegHead& head)
    {
        NFrame frame{ this->position, static_cast<quint32>(std::min<quint64>(head.GetFrameSize(), this->end - this->position)) };
        const size_t sideStart = NMpegHead::SIZE + (head.hasCrc ? NMpegHead::CRC_SIZE : 0);
        const size_t soundStart = sideStart + head.GetSideSize();
        const std::span<const quint8> side = Peek(this->position + sideStart, 2);
        if(head.layer == 3 && side.size() == 2 && frame.size > soundStart)
        {
            constexpr int UNUSED_BITS = 7;
            frame.borrowed = head.version == 1 ? static_cast<quint16>((side[0] << 8 | side[1]) >> UNUSED_BITS) : side[0];
            frame.soundSize = static_cast<quint16>(frame.size - soundStart);
        }
        return frame;
    }

    const NFileReader* file;
    quint64 position;
    quint64 end;
    quint64 expected = 0;
    std::optional<NMpegHead> stream;
    QByteArray buffer;
    quint64 bufferStart = 0;
};

// What the first frame says if it has no sound
struct NStreamInfo
{
    bool isInfo = false;
    quint32 delay = 0;   // samples at the start that the encoder has added
    quint32 padding = 0; // and at the end
};

[[nodiscard]] NStreamInfo ReadInfo(const QByteArray& frame, const NMpegHead& head)
{
    constexpr qsizetype ENCODER_OFFSET = 120;
    constexpr qsizetype DELAY_OFFSET = ENCODER_OFFSET + 21;
    constexpr qsizetype DELAY_SIZE = 3;
    constexpr quint32 ALL_FIELDS = 15;
    constexpr qsizetype OTHER_OFFSET = 36; // of the kind that Fraunhofer uses
    constexpr int DELAY_BITS = 12;
    NStreamInfo info;
    const QByteArray data = frame.mid(static_cast<qsizetype>(NMpegHead::SIZE + head.GetSideSize()));
    info.isInfo = head.layer == 3 && (data.startsWith("Xing") || data.startsWith("Info") || frame.mid(OTHER_OFFSET).startsWith("VBRI"));
    const QByteArray encoder = data.mid(ENCODER_OFFSET, 4);
    const bool hasDelay = info.isInfo && data.size() >= DELAY_OFFSET + DELAY_SIZE && qFromBigEndian<quint32>(data.constData() + 4) == ALL_FIELDS && (encoder == "LAME" || encoder == "Lavf" || encoder == "Lavc" || encoder == "NoAd");
    if(hasDelay)
    {
        const quint32 both = qFromBigEndian<quint32>(data.constData() + DELAY_OFFSET - 1) & 0xFFFFFF;
        info.delay = both >> DELAY_BITS;
        info.padding = both & ((1U << DELAY_BITS) - 1);
    }
    return info;
}

}

QStringList NMpegFormat::GetSuffixes() const
{
    return { QStringLiteral("mp3"), QStringLiteral("mp2"), QStringLiteral("mp1") };
}

bool NMpegFormat::IsMatch(const NFileReader& file) const
{
    constexpr quint64 MAX_GAP = 64 * 1024; // some tags are longer than they say, and some files start with silence
    const bool hasTag = file.Peek(0, 3) == "ID3";
    const bool hasName = GetSuffixes().contains(QFileInfo(file.GetPath()).suffix(), Qt::CaseInsensitive);
    const QByteArray mark = file.Peek(0, 1);
    if(!hasTag && !hasName && !mark.startsWith('\xFF'))
    {
        return false;
    }
    NSoundTags tags;
    const quint64 start = hasTag ? tags.ReadStart(file) : 0;
    NFrameFinder finder(file, start, std::min(file.GetSize(), start + (hasTag || hasName ? MAX_GAP : 2 * NMpegHead::MAX_FRAME_SIZE)));
    NMpegHead head;
    NFrameFinder::NFrame frame;
    const bool isMatch = finder.Next(head, frame) && (hasTag || hasName || frame.offset == 0);
    return isMatch;
}

NAudioContent NMpegFormat::ReadContent(const NFileReaderPtr& file) const
{
    constexpr quint32 DECODER_DELAY = 529; // samples
    NAudioContent content;
    const quint64 start = content.tags.ReadStart(*file);
    const quint64 end = content.tags.ReadEnd(*file);
    NFrameFinder finder(*file, start, end);
    NMpegHead first;
    NFrameFinder::NFrame frame;
    std::vector<NFrameFinder::NFrame> frames;
    NStreamInfo info;
    NPacketSound sound;
    for(NMpegHead head; finder.Next(head, frame);)
    {
        if(frames.empty() && !info.isInfo)
        {
            first = head;
            info = ReadInfo(file->ReadBlock(frame.offset, frame.size), head);
            if(info.isInfo)
            {
                continue;
            }
        }
        frames.push_back(frame);
        sound.counts.push_back(head.GetCount());
    }
    content.codec = QStringLiteral("MP%1").arg(first.layer);
    if(frames.empty())
    {
        ThrowDamaged();
    }
    sound.format = { first.GetRate(), first.GetChannels() };
    const quint64 total = quint64{ first.GetCount() } * frames.size();
    sound.skip = info.delay > 0 ? info.delay + DECODER_DELAY : 0;
    sound.count = total - std::min<quint64>(total, sound.skip + (info.padding > DECODER_DELAY ? info.padding - DECODER_DELAY : 0));
    sound.makeDecoder = [channels = sound.format.channels]
    {
        NPacketDecoderPtr decoder = std::make_unique<NMpegDecoder>(channels);
        return decoder;
    };
    const auto shared = std::make_shared<const std::vector<NFrameFinder::NFrame>>(std::move(frames));
    sound.read = [file, shared](size_t index)
    {
        const QByteArray data = file->ReadBlock((*shared)[index].offset, (*shared)[index].size);
        return data;
    };
    sound.findStart = [shared](size_t index)
    {
        // The filters need what was before, and these frames need the bytes that they have borrowed.
        constexpr size_t FILTER_FRAMES = 2;
        const size_t needed = index - std::min(index, FILTER_FRAMES);
        size_t found = needed;
        for(size_t frame = needed; frame <= index; frame++)
        {
            size_t missing = (*shared)[frame].borrowed;
            size_t place = frame;
            while(missing > 0 && place > 0)
            {
                place--;
                missing -= std::min<size_t>(missing, (*shared)[place].soundSize);
            }
            found = std::min(found, place);
        }
        return found;
    };
    content.sound = NPacketSound::MakeSound(std::move(sound));
    return content;
}

}
