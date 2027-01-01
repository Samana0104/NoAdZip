#include "NDsdFile.h"

#include "NBlockSource.h"
#include "NByteBuilder.h"
#include "NDstBlock.h"

namespace NoAdZip
{

namespace
{

constexpr size_t BLOCK_SIZE = 4096; // of each channel

[[nodiscard]] QByteArray MakeHead(const NDsdSound& sound, quint64 dataSize)
{
    constexpr quint64 FILE_PART_SIZE = 28;
    constexpr quint64 FORMAT_PART_SIZE = 52;
    constexpr quint64 DATA_HEAD_SIZE = 12;
    // For 1 to 6 channels: mono, stereo, 3, 4, 5, and 5.1
    static constexpr std::array<quint32, NDsdFile::MAX_CHANNELS + 1> KINDS{ 0, 1, 2, 3, 4, 6, 7 };
    NByteBuilder head;
    head.AddBytes(QByteArrayLiteral("DSD "));
    head.AddLe(FILE_PART_SIZE);
    head.AddLe(FILE_PART_SIZE + FORMAT_PART_SIZE + DATA_HEAD_SIZE + dataSize);
    head.AddLe(quint64{ 0 }); // no tags
    head.AddBytes(QByteArrayLiteral("fmt "));
    head.AddLe(FORMAT_PART_SIZE);
    head.AddLe(quint32{ 1 }); // version
    head.AddLe(quint32{ 0 }); // not packed
    head.AddLe(KINDS[sound.channels]);
    head.AddLe(quint32{ sound.channels });
    head.AddLe(sound.rate);
    head.AddLe(quint32{ 1 }); // the lowest bit comes first
    head.AddLe(sound.count * 8);
    head.AddLe(static_cast<quint32>(BLOCK_SIZE));
    head.AddLe(quint32{ 0 });
    head.AddBytes(QByteArrayLiteral("data"));
    head.AddLe(DATA_HEAD_SIZE + dataSize);
    return QByteArray(reinterpret_cast<const char*>(head.GetBytes().data()), static_cast<qsizetype>(head.GetBytes().size()));
}

[[nodiscard]] consteval std::array<quint8, 256> MakeReversed()
{
    std::array<quint8, 256> table{};
    for(size_t index = 0; index < table.size(); index++)
    {
        for(size_t bit = 0; bit < 8; bit++)
        {
            table[index] |= static_cast<quint8>((index >> bit & 1) << (7 - bit));
        }
    }
    return table;
}

// Puts blocks of one channel in turn, and turns the bits of each byte around.
class NBlockSplitter final : public NByteSource
{
public:
    NBlockSplitter(QByteArray head, NSourcePtr source, unsigned channels, quint64 count)
        : source(std::move(source))
        , channels(channels)
        , left(count)
        , block(head.begin(), head.end())
    {
    }

    [[nodiscard]] size_t Read(quint8* out, size_t size) override
    {
        if(this->position == this->block.size() && this->left > 0)
        {
            Fill();
        }
        const size_t count = std::min(size, this->block.size() - this->position);
        std::copy_n(this->block.begin() + static_cast<ptrdiff_t>(this->position), count, out);
        this->position += count;
        return count;
    }

private:
    void Fill()
    {
        const size_t count = static_cast<size_t>(std::min<quint64>(BLOCK_SIZE, this->left));
        this->mixed.resize(count * this->channels);
        this->source->ReadExact(this->mixed.data(), this->mixed.size());
        this->block.assign(BLOCK_SIZE * this->channels, 0);
        for(size_t index = 0; index < this->mixed.size(); index++)
        {
            const size_t channel = index % this->channels;
            this->block[channel * BLOCK_SIZE + index / this->channels] = NDsdFile::Reverse(this->mixed[index]);
        }
        this->left -= count;
        this->position = 0;
    }

    NSourcePtr source;
    unsigned channels;
    quint64 left; // bytes of each channel
    std::vector<quint8> mixed;
    std::vector<quint8> block; // at first the head of the file
    size_t position = 0;
};

}

quint8 NDsdFile::Reverse(quint8 byte)
{
    static constexpr std::array<quint8, 256> REVERSED = MakeReversed();
    return REVERSED[byte];
}

NDsdFile::NFile NDsdFile::Make(const NDsdSound& sound, quint64 start, quint64 end)
{
    constexpr quint64 MAX_COUNT = 1ULL << 48;
    if(sound.channels == 0 || sound.channels > MAX_CHANNELS)
    {
        ThrowUnsupported(QStringLiteral("DSD"));
    }
    if(sound.rate == 0 || sound.count > MAX_COUNT)
    {
        ThrowDamaged();
    }
    NDsdSound part = sound;
    part.count = end - start;
    const quint64 dataSize = (part.count + BLOCK_SIZE - 1) / BLOCK_SIZE * BLOCK_SIZE * part.channels;
    const QByteArray head = MakeHead(part, dataSize);
    return { dataSize + static_cast<quint64>(head.size()), [part, start, head]
             {
                 NSourcePtr source = std::make_unique<NBlockSplitter>(head, part.open(start), part.channels, part.count);
                 return source;
             } };
}

void NDsdFile::Add(NPackedReader& reader, const QString& name, const NDsdSound& sound, const std::vector<NSoundTrack>& tracks)
{
    const auto addFile = [&reader, &sound](const QString& path, quint64 start, quint64 end)
    {
        const NFile file = Make(sound, start, end);
        NArchiveEntry entry;
        entry.path = path + QStringLiteral(".dsf");
        entry.size = static_cast<qint64>(file.size);
        reader.AddFile(std::move(entry), file.size, std::nullopt, file.open);
    };
    std::vector<NSoundTrack> used;
    for(const NSoundTrack& track : tracks)
    {
        if(track.start < sound.count && (used.empty() || track.start > used.back().start))
        {
            used.push_back(track);
        }
    }
    if(used.size() < 2)
    {
        addFile(name, 0, sound.count);
        return;
    }
    used.front().start = 0;
    for(size_t index = 0; index < used.size(); index++)
    {
        addFile(NSoundFiles::GetTrackName(used[index].number, used[index].title), used[index].start, index + 1 < used.size() ? used[index + 1].start : sound.count);
    }
}

NSourcePtr NDsdFile::OpenDst(const NDsdSound& sound, NNextFrame next)
{
    constexpr size_t FRAMES_IN_BLOCK = 16; // so that threads do not wait for each other all the time
    const size_t frameCount = sound.GetFrameCount();
    const unsigned channels = sound.channels;
    const quint64 blockSize = quint64{ FRAMES_IN_BLOCK } * frameCount * channels;
    NSourcePtr source = std::make_unique<NBlockSource>(blockSize, [next = std::move(next), channels, frameCount]
                                                       {
                                                           std::vector<QByteArray> frames;
                                                           for(QByteArray frame = next(); !frame.isEmpty(); frame = frames.size() < FRAMES_IN_BLOCK ? next() : QByteArray())
                                                           {
                                                               frames.push_back(frame);
                                                           }
                                                           NBlockSource::NWork work;
                                                           if(!frames.empty())
                                                           {
                                                               work = [frames, channels, frameCount]
                                                               {
                                                                   NBlockSource::NBlock data;
                                                                   for(const QByteArray& frame : frames)
                                                                   {
                                                                       NDstBlock::Unpack(frame, channels, frameCount, data);
                                                                   }
                                                                   return [data = std::move(data)]() mutable
                                                                   {
                                                                       return std::move(data);
                                                                   };
                                                               };
                                                           }
                                                           return work;
                                                       });
    return source;
}

}
