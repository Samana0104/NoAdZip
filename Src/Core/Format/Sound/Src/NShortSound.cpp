#include "NShortSound.h"

#include <QtEndian>

#include "NSoundInput.h"
#include "NSoundSpeakers.h"
#include "NWaveReader.h"

namespace NoAdZip
{

NShortSound::NShortSound(const NPackItem& item)
    : fileSize(item.size)
{
    NAudioContent content = NSoundInput::OpenFile(item);
    if(!content.sound)
    {
        ThrowUnsupported(item.path); // the single bits of an SACD
    }
    this->sound = std::move(*content.sound);
    this->count = this->sound.count ? *this->sound.count : NSoundInput::CountSamples(this->sound);
}

unsigned NShortSound::GetChannels() const
{
    return this->sound.format.channels;
}

quint32 NShortSound::GetRate() const
{
    return this->sound.format.rate;
}

quint64 NShortSound::GetCount() const
{
    return this->count;
}

quint64 NShortSound::GetSize() const
{
    return this->count * GetChannels() * sizeof(qint16);
}

quint32 NShortSound::GetSpeakers() const
{
    const quint32 speakers = NSoundSpeakers::Get(this->sound.format);
    return speakers;
}

void NShortSound::Read(const NPackMonitor& monitor, const NUse& use) const
{
    constexpr size_t BLOCK = 64 * 1024; // samples of each channel
    constexpr float SCALE = 32768;
    const size_t channels = GetChannels();
    NWaveReader reader(this->sound.open(), this->sound.format, GetChannels(), GetRate());
    std::vector<qint16> samples;
    quint64 reported = 0;
    for(quint64 pos = 0; pos < this->count;)
    {
        const size_t wanted = static_cast<size_t>(std::min<quint64>(BLOCK, this->count - pos));
        std::vector<float> block = reader.Read(wanted);
        block.resize(wanted * channels);
        samples.resize(block.size());
        std::ranges::transform(block, samples.begin(), [](float sample)
                               {
                                   return static_cast<qint16>(std::clamp(std::lround(sample * SCALE), long{ std::numeric_limits<qint16>::min() }, long{ std::numeric_limits<qint16>::max() }));
                               });
        use(samples);
        pos += wanted;
        const quint64 done = this->fileSize * pos / this->count;
        monitor.Advance(done - reported);
        reported = done;
    }
}

void NShortSound::Write(const NPackMonitor& monitor, NByteSink& sink) const
{
    Read(monitor, [&sink](std::span<const qint16> samples)
         {
             std::vector<quint8> bytes(samples.size_bytes());
             qToLittleEndian<qint16>(samples.data(), static_cast<qsizetype>(samples.size()), bytes.data());
             sink.Write(bytes);
         });
}

}
