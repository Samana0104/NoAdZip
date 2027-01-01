#include "NAacDecoder.h"

#include "NAacPredictor.h"
#include "NAacStream.h"
#include "NArchiveError.h"
#include "NBandReplicator.h"
#include "NCosineTransform.h"

namespace NoAdZip
{

namespace
{

constexpr size_t SIZE = NAacTables::FRAME_SIZE;
constexpr size_t SHORT_SIZE = NAacTables::SHORT_SIZE;
constexpr size_t MAX_ELEMENTS = 64; // in one packet

using NSound = std::vector<float>;

// What a channel keeps from one packet to the next
struct NChannel
{
    std::array<float, SIZE> rest{}; // that the next packet adds
    bool isKaiser = false;          // the shape of the last window
    std::unique_ptr<NAacPredictor> predictor;
};

// Turns the spectrum into sound.
void MakeSound(const NAacStream& stream, NChannel& channel, NSound& out)
{
    static const NCosineTransform LONG(SIZE);
    static const NCosineTransform SHORT(SHORT_SIZE);
    constexpr float SCALE = 1.0F / SIZE;
    constexpr float SHORT_SCALE = 1.0F / SHORT_SIZE;
    constexpr size_t FLAT_SIZE = (SIZE - SHORT_SIZE) / 2; // next to the slopes of short windows
    const NAacLayout& layout = stream.layout;
    const std::span<const float> longRise = NAacTables::GetWindow(false, channel.isKaiser);
    const std::span<const float> longFall = NAacTables::GetWindow(false, layout.isKaiser);
    const std::span<const float> shortRise = NAacTables::GetWindow(true, channel.isKaiser);
    const std::span<const float> shortFall = NAacTables::GetWindow(true, layout.isKaiser);
    std::array<float, 2 * SIZE> block{};
    if(layout.IsShort())
    {
        for(size_t window = 0; window < NAacTables::SHORT_COUNT; window++)
        {
            std::array<float, 2 * SHORT_SIZE> part{};
            SHORT.Join(std::span(stream.values).subspan(window * SHORT_SIZE, SHORT_SIZE), part);
            const std::span<const float> rise = window == 0 ? shortRise : shortFall;
            float* const target = block.data() + FLAT_SIZE + window * SHORT_SIZE;
            for(size_t index = 0; index < SHORT_SIZE; index++)
            {
                target[index] += part[index] * rise[index] * SHORT_SCALE;
                target[SHORT_SIZE + index] += part[SHORT_SIZE + index] * shortFall[SHORT_SIZE - 1 - index] * SHORT_SCALE;
            }
        }
    }
    else
    {
        LONG.Join(stream.values, block);
        for(size_t index = 0; index < SIZE; index++)
        {
            const size_t slope = index - std::min(index, FLAT_SIZE);
            const float rise = layout.sequence != NAacLayout::STOP ? longRise[index] : index < FLAT_SIZE ? 0
                                                                                   : slope < SHORT_SIZE  ? shortRise[slope]
                                                                                                         : 1;
            const float fall = layout.sequence != NAacLayout::START ? longFall[SIZE - 1 - index] : index < FLAT_SIZE ? 1
                                                                                               : slope < SHORT_SIZE  ? shortFall[SHORT_SIZE - 1 - slope]
                                                                                                                     : 0;
            block[index] *= rise * SCALE;
            block[SIZE + index] *= fall * SCALE;
        }
    }
    out.resize(SIZE);
    for(size_t index = 0; index < SIZE; index++)
    {
        out[index] = block[index] + channel.rest[index];
        channel.rest[index] = block[SIZE + index];
    }
    channel.isKaiser = layout.isKaiser;
}

// Turns middle and side back into left and right, and puts sound between the speakers.
void MixPair(NAacStream& left, NAacStream& right, const std::vector<bool>& isMixed)
{
    const size_t bandCount = right.layout.bandCount;
    right.ForBands([&left, &right, &isMixed, bandCount](size_t group, size_t band, size_t start, size_t end)
                   {
                       const size_t place = group * bandCount + band;
                       const bool isMiddle = place < isMixed.size() && isMixed[place];
                       const quint8 book = right.GetBook(group, band);
                       if(book >= NAacTables::OPPOSITE_PLACE)
                       {
                           constexpr int MAX_PLACE = 255;
                           const bool isOpposite = (book == NAacTables::OPPOSITE_PLACE) != isMiddle;
                           const float scale = std::exp2(static_cast<float>(std::clamp(right.GetFactor(group, band), -MAX_PLACE, MAX_PLACE)) * -0.25F) * (isOpposite ? -1.0F : 1.0F);
                           for(size_t index = start; index < end; index++)
                           {
                               right.values[index] = left.values[index] * scale;
                           }
                       }
                       else if(isMiddle && book < NAacTables::NOISE && left.GetBook(group, band) < NAacTables::NOISE)
                       {
                           for(size_t index = start; index < end; index++)
                           {
                               const float middle = left.values[index];
                               left.values[index] = middle + right.values[index];
                               right.values[index] = middle - right.values[index];
                           }
                       }
                   });
}

}

NSoundFormat NAacDecoder::NOutput::GetFormat() const
{
    NSoundFormat format;
    format.rate = this->setup.GetRate() * (this->hasReplication && !this->setup.keepsRate ? 2 : 1);
    format.channels = this->setup.channelCount == 1 && this->hasStereoParts ? 2 : this->setup.channelCount;
    format.speakers = format.channels == this->setup.channelCount ? this->setup.speakers : 0;
    return format;
}

quint32 NAacDecoder::NOutput::GetCount() const
{
    return static_cast<quint32>(SIZE) * (this->hasReplication && !this->setup.keepsRate ? 2 : 1);
}

class NAacDecoder::NState final
{
public:
    explicit NState(const NOutput& output)
        : output(output)
    {
    }

    // Returns the sound of all channels in the order of the WAV file.
    [[nodiscard]] std::vector<NSound> Decode(std::span<const quint8> packet)
    {
        NBitSpan bits(packet);
        std::vector<NSound> sound;
        std::vector<NFound> found;
        const auto checkEnd = [&bits]
        {
            if(bits.IsPastEnd())
            {
                ThrowDamaged();
            }
        };
        for(size_t count = 0; count < MAX_ELEMENTS && bits.GetPos() + 3 <= bits.GetSize(); count++)
        {
            const auto element = static_cast<NAacSetup::NElement>(bits.Read(3));
            if(element == NAacSetup::END)
            {
                break;
            }
            switch(element)
            {
            case NAacSetup::SINGLE:
            case NAacSetup::PAIR:
            case NAacSetup::DEEP:
                found.push_back(ReadSound(bits, element, found));
                break;
            case NAacSetup::COUPLED:
                ThrowUnsupported(QStringLiteral("AAC CCE"));
                break;
            case NAacSetup::DATA:
            {
                bits.Skip(4);
                const bool isAligned = bits.ReadFlag();
                size_t size = bits.Read(8);
                size += size == 255 ? bits.Read(8) : 0;
                bits.SetPos(isAligned ? (bits.GetPos() + 7) / 8 * 8 : bits.GetPos());
                bits.Skip(size * 8);
                break;
            }
            case NAacSetup::LAYOUT:
                if(this->output.setup.places.empty())
                {
                    this->output.setup.ReadLayout(bits);
                }
                else
                {
                    NAacSetup().ReadLayout(bits);
                }
                break;
            default:
                ReadFill(bits, found);
                break;
            }
            checkEnd();
        }
        return Finish(found);
    }

    [[nodiscard]] const NOutput& GetOutput() const
    {
        return this->output;
    }

private:
    // An element with sound
    struct NFound
    {
        size_t place = 0;
        size_t channelCount = 1;
        std::array<NSound, 2> sound;
    };

    [[nodiscard]] size_t FindPlace(NAacSetup::NElement element, quint32 number, const std::vector<NFound>& found) const
    {
        const auto isFree = [&found](size_t place)
        {
            return std::ranges::find(found, place, &NFound::place) == found.end();
        };
        const std::vector<NAacSetup::NPlace>& places = this->output.setup.places;
        for(const bool needsNumber : { true, false })
        {
            for(size_t place = 0; place < places.size(); place++)
            {
                if(places[place].element == element && isFree(place) && (!needsNumber || (places[place].hasNumber && places[place].number == number)))
                {
                    return place;
                }
            }
        }
        // Some stations put a single channel into a stream that says it has two.
        if(element == NAacSetup::SINGLE && places.size() == 1 && isFree(0))
        {
            return 0;
        }
        ThrowDamaged();
    }

    [[nodiscard]] NFound ReadSound(NBitSpan& bits, NAacSetup::NElement element, const std::vector<NFound>& found)
    {
        const quint8 rateIndex = this->output.setup.rateIndex;
        const bool isMain = this->output.setup.profile == NAacSetup::MAIN;
        if(this->output.setup.places.empty())
        {
            ThrowDamaged();
        }
        NFound item;
        item.place = FindPlace(element, bits.Read(4), found);
        item.channelCount = element == NAacSetup::PAIR ? 2 : 1;
        std::array<NAacStream, 2> streams;
        std::vector<bool> isMixed;
        bool hasLayout = false;
        if(element == NAacSetup::PAIR)
        {
            hasLayout = bits.ReadFlag();
            if(hasLayout)
            {
                constexpr quint32 SOME = 1;
                constexpr quint32 ALL = 2;
                streams[0].layout.Read(bits, rateIndex, isMain);
                streams[1].layout = streams[0].layout;
                const quint32 kind = bits.Read(2);
                const size_t count = streams[0].layout.groups.size() * streams[0].layout.bandCount;
                isMixed.assign(count, kind == ALL);
                for(size_t band = 0; band < count && kind == SOME; band++)
                {
                    isMixed[band] = bits.ReadFlag();
                }
            }
        }
        for(NAacStream& stream : std::span(streams).first(item.channelCount))
        {
            stream.Read(bits, rateIndex, hasLayout, isMain);
            stream.MakeValues(this->random);
        }
        if(hasLayout)
        {
            streams[1].CopyNoise(streams[0], isMixed);
        }
        this->channels.resize(std::max(this->channels.size(), (item.place + 1) * 2));
        if(item.channelCount == 2)
        {
            MixPair(streams[0], streams[1], isMixed);
        }
        for(size_t index = 0; index < item.channelCount; index++)
        {
            NChannel& channel = this->channels[item.place * 2 + index];
            if(isMain)
            {
                channel.predictor = channel.predictor ? std::move(channel.predictor) : std::make_unique<NAacPredictor>();
                channel.predictor->Process(streams[index], rateIndex);
            }
            streams[index].Filter();
            MakeSound(streams[index], channel, item.sound[index]);
        }
        return item;
    }

    // Packets are filled up with this. It can also hold the high tones of the element before it.
    void ReadFill(NBitSpan& bits, const std::vector<NFound>& found)
    {
        constexpr quint32 MORE = 15;
        constexpr quint32 REPLICATION = 13;
        constexpr quint32 CHECKED_REPLICATION = 14;
        size_t size = bits.Read(4);
        size += size == MORE ? bits.Read(8) - size_t{ 1 } : 0;
        const size_t end = bits.GetPos() + size * 8;
        if(size > 0 && end <= bits.GetSize())
        {
            const quint32 kind = bits.Read(4);
            const bool isReplication = kind == REPLICATION || kind == CHECKED_REPLICATION;
            if(isReplication && !found.empty() && this->output.setup.places[found.back().place].element != NAacSetup::DEEP)
            {
                const NFound& item = found.back();
                this->replicators.resize(std::max(this->replicators.size(), item.place + 1));
                std::unique_ptr<NBandReplicator>& replicator = this->replicators[item.place];
                if(!replicator)
                {
                    replicator = std::make_unique<NBandReplicator>(this->output.setup.GetRate(), item.channelCount, !this->output.setup.keepsRate);
                }
                replicator->Read(bits, end, kind == CHECKED_REPLICATION);
                this->output.hasReplication = true;
                this->output.hasStereoParts = this->output.hasStereoParts || (replicator->HasStereoParts() && this->output.setup.channelCount == 1);
            }
        }
        bits.SetPos(end);
    }

    [[nodiscard]] std::vector<NSound> Finish(std::vector<NFound>& found)
    {
        const size_t count = this->output.GetCount();
        std::vector<NSound> sound(this->output.GetFormat().channels, NSound(count));
        for(NFound& item : found)
        {
            const NAacSetup::NPlace& place = this->output.setup.places[item.place];
            if(this->output.hasReplication)
            {
                // Elements without high tones only get the higher rate.
                this->replicators.resize(std::max(this->replicators.size(), item.place + 1));
                std::unique_ptr<NBandReplicator>& replicator = this->replicators[item.place];
                if(!replicator)
                {
                    replicator = std::make_unique<NBandReplicator>(this->output.setup.GetRate(), item.channelCount, !this->output.setup.keepsRate);
                }
                replicator->Process(item.sound, this->output.hasStereoParts);
            }
            if(this->output.hasStereoParts)
            {
                sound[0] = std::move(item.sound[0]);
                sound[1] = std::move(item.sound[1]);
                break;
            }
            if(item.channelCount == 1 && place.element == NAacSetup::PAIR)
            {
                item.sound[1] = item.sound[0];
                item.channelCount = 2;
            }
            for(size_t channel = 0; channel < item.channelCount; channel++)
            {
                sound[place.channels[channel]] = std::move(item.sound[channel]);
            }
        }
        return sound;
    }

    NOutput output;
    std::vector<NChannel> channels; // two for each place
    std::vector<std::unique_ptr<NBandReplicator>> replicators;
    quint32 random = 1;
};

NAacDecoder::NAacDecoder(const NOutput& output)
    : state(std::make_unique<NState>(output))
{
}

NAacDecoder::~NAacDecoder() = default;

void NAacDecoder::Decode(std::span<const quint8> packet, NSampleSource::NSamples& out)
{
    constexpr float LOWEST = -32768;
    constexpr float HIGHEST = 32767;
    std::vector<NSound> sound;
    try
    {
        sound = this->state->Decode(packet);
    }
    catch(const NArchiveError& error)
    {
        if(error.GetKind() != NArchiveErrorKind::DAMAGED)
        {
            throw;
        }
        sound.assign(this->state->GetOutput().GetFormat().channels, NSound(this->state->GetOutput().GetCount()));
    }
    const size_t count = sound.empty() ? 0 : sound.front().size();
    for(size_t index = 0; index < count; index++)
    {
        for(const NSound& channel : sound)
        {
            out.push_back(static_cast<qint32>(std::lrint(std::clamp(channel[index], LOWEST, HIGHEST))));
        }
    }
}

NAacDecoder::NOutput NAacDecoder::FindOutput(const NAacSetup& setup, const std::vector<QByteArray>& packets)
{
    NState state({ setup });
    size_t failed = 0;
    for(const QByteArray& packet : packets)
    {
        try
        {
            static_cast<void>(state.Decode({ reinterpret_cast<const quint8*>(packet.constData()), static_cast<size_t>(packet.size()) }));
        }
        catch(const NArchiveError& error)
        {
            failed++;
            if(error.GetKind() != NArchiveErrorKind::DAMAGED || failed == packets.size())
            {
                throw;
            }
        }
    }
    return state.GetOutput();
}

}
