#include "NPacketSound.h"

#include "NArchiveError.h"

namespace NoAdZip
{

namespace
{

using NSamples = NSampleSource::NSamples;

// Unpacks all packets with one decoder.
class NPacketSource final : public NSampleSource
{
public:
    explicit NPacketSource(std::shared_ptr<const NPacketSound> sound)
        : NSampleSource(sound->format)
        , sound(std::move(sound))
        , decoder(this->sound->makeDecoder())
        , skip(this->sound->skip * this->sound->format.channels)
        , left(this->sound->count * this->sound->format.channels)
    {
    }

private:
    void ReadSamples(NSamples& samples) override
    {
        while(samples.empty() && this->left > 0)
        {
            if(this->index >= this->sound->counts.size())
            {
                ThrowDamaged();
            }
            const QByteArray packet = this->sound->read(this->index);
            this->decoder->Decode({ reinterpret_cast<const quint8*>(packet.constData()), static_cast<size_t>(packet.size()) }, samples);
            samples.resize(size_t{ this->sound->counts[this->index] } * this->sound->format.channels);
            this->index++;
            const size_t dropped = static_cast<size_t>(std::min<quint64>(samples.size(), this->skip));
            samples.erase(samples.begin(), samples.begin() + static_cast<ptrdiff_t>(dropped));
            this->skip -= dropped;
            samples.resize(static_cast<size_t>(std::min<quint64>(samples.size(), this->left)));
            this->left -= samples.size();
        }
    }

    std::shared_ptr<const NPacketSound> sound;
    NPacketDecoderPtr decoder;
    size_t index = 0;
    quint64 skip;
    quint64 left;
};

// The packets that one thread unpacks
struct NPacketBlock
{
    size_t first = 0;
    size_t end = 0;
    quint64 skip = 0; // samples of each channel
    quint32 count = 0;
};

[[nodiscard]] std::vector<NPacketBlock> MakeBlocks(const NPacketSound& sound)
{
    constexpr quint64 MIN_COUNT = 64 * 1024; // so that the packets in front of a block cost little
    std::vector<NPacketBlock> blocks;
    quint64 pos = 0;
    const quint64 end = sound.skip + sound.count;
    for(size_t index = 0; index < sound.counts.size() && pos < end; index++)
    {
        const quint64 next = pos + sound.counts[index];
        if(next > sound.skip)
        {
            if(blocks.empty() || blocks.back().count >= MIN_COUNT)
            {
                blocks.push_back({ index, index, sound.skip > pos ? sound.skip - pos : 0, 0 });
            }
            blocks.back().end = index + 1;
            blocks.back().count += static_cast<quint32>(std::min(next, end) - std::max(pos, sound.skip));
        }
        pos = next;
    }
    return blocks;
}

void Unpack(const NPacketSound& sound, const NPacketBlock& block, NSamples& out)
{
    const NPacketDecoderPtr decoder = sound.makeDecoder();
    NSamples samples;
    for(size_t index = sound.findStart(block.first); index < block.end; index++)
    {
        if(index <= block.first)
        {
            samples.clear();
        }
        const size_t wanted = samples.size() + size_t{ sound.counts[index] } * sound.format.channels;
        const QByteArray packet = sound.read(index);
        decoder->Decode({ reinterpret_cast<const quint8*>(packet.constData()), static_cast<size_t>(packet.size()) }, samples);
        samples.resize(wanted);
    }
    const auto start = samples.begin() + static_cast<ptrdiff_t>(block.skip * sound.format.channels);
    out.insert(out.end(), start, start + static_cast<ptrdiff_t>(size_t{ block.count } * sound.format.channels));
}

}

NSound NPacketSound::MakeSound(NPacketSound sound)
{
    const quint64 total = std::accumulate(sound.counts.begin(), sound.counts.end(), quint64{ 0 });
    sound.skip = std::min(sound.skip, total);
    sound.count = std::min(sound.count, total - sound.skip);
    const auto shared = std::make_shared<const NPacketSound>(std::move(sound));
    NSound made;
    made.format = shared->format;
    made.count = shared->count;
    if(shared->findStart)
    {
        made.open = [shared]
        {
            const std::vector<NPacketBlock> blocks = MakeBlocks(*shared);
            std::vector<quint32> counts;
            std::ranges::transform(blocks, std::back_inserter(counts), &NPacketBlock::count);
            NSourcePtr source = NSoundFiles::OpenBlocks(shared->format, std::move(counts), [shared, blocks](size_t index, NSamples& out)
                                                        {
                                                            Unpack(*shared, blocks[index], out);
                                                        });
            return source;
        };
    }
    else
    {
        made.open = [shared]
        {
            NSourcePtr source = std::make_unique<NPacketSource>(shared);
            return source;
        };
    }
    return made;
}

}
