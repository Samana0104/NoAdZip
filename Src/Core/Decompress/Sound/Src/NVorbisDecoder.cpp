#include "NVorbisDecoder.h"

#include "NArchiveError.h"
#include "NCosineTransform.h"
#include "NSoundSpeakers.h"

namespace NoAdZip
{

namespace
{

constexpr size_t MAX_SIZE_BITS = 13;

// The transform for a block of 2 to the power of this many samples
[[nodiscard]] const NCosineTransform& GetTransform(size_t blockSize)
{
    static std::array<std::once_flag, MAX_SIZE_BITS + 1> flags;
    static std::array<std::unique_ptr<const NCosineTransform>, MAX_SIZE_BITS + 1> transforms;
    const size_t bits = static_cast<size_t>(std::bit_width(blockSize)) - 1;
    std::call_once(flags[bits], [bits, blockSize]
                   {
                       transforms[bits] = std::make_unique<const NCosineTransform>(blockSize / 2);
                   });
    return *transforms[bits];
}

}

NVorbisDecoder::NVorbisDecoder(std::shared_ptr<const NVorbisSetup> setup)
    : setup(std::move(setup))
    , order(GetOrder(this->setup->channels))
{
}

NSoundFormat NVorbisDecoder::GetFormat(const NVorbisSetup& setup)
{
    using NSpeakers = NSoundSpeakers;
    constexpr size_t SEVEN = 7;
    NSoundFormat format;
    format.rate = setup.rate;
    format.channels = setup.channels;
    format.speakers = setup.channels == SEVEN ? NSpeakers::FRONT_LEFT | NSpeakers::FRONT_RIGHT | NSpeakers::FRONT_CENTER | NSpeakers::DEEP | NSpeakers::BACK_CENTER | NSpeakers::SIDE_LEFT | NSpeakers::SIDE_RIGHT : 0U;
    return format;
}

std::vector<size_t> NVorbisDecoder::GetOrder(size_t channels)
{
    static const std::array<std::vector<size_t>, 9> ORDERS{ { {}, { 0 }, { 0, 1 }, { 0, 2, 1 }, { 0, 1, 2, 3 }, { 0, 2, 1, 3, 4 }, { 0, 2, 1, 5, 3, 4 }, { 0, 2, 1, 6, 5, 3, 4 }, { 0, 2, 1, 7, 5, 6, 3, 4 } } };
    std::vector<size_t> order(channels);
    std::iota(order.begin(), order.end(), size_t{ 0 });
    return channels < ORDERS.size() ? ORDERS[channels] : order;
}

void NVorbisDecoder::Decode(std::span<const quint8> packet, NSampleSource::NSamples& out)
{
    constexpr float LOWEST = -32768;
    constexpr float HIGHEST = 32767;
    const std::optional<size_t> size = packet.empty() ? std::nullopt : this->setup->GetBlockSize(packet.front());
    if(!size)
    {
        return;
    }
    NVorbisBits bits(packet);
    static_cast<void>(bits.Read(1));
    const NVorbisSetup::NMode& mode = this->setup->modes[bits.Read(this->setup->GetModeBits())];
    if(mode.isLong)
    {
        static_cast<void>(bits.Read(2)); // the sizes of the blocks around it, which the decoder knows
    }
    const std::vector<NSpectrum> spectra = ReadSpectra(bits, mode);

    const size_t half = *size / 2;
    const size_t lastHalf = this->rest.empty() ? 0 : this->rest.front().size();
    const size_t count = lastHalf == 0 ? 0 : (lastHalf + half) / 2;
    const size_t slope = std::min(lastHalf, half);
    std::vector<float> window(slope);
    for(size_t index = 0; index < slope; index++)
    {
        constexpr float HALF_PI = std::numbers::pi_v<float> / 2;
        const float rise = std::sin((static_cast<float>(index) + 0.5F) / static_cast<float>(slope) * HALF_PI);
        window[index] = std::sin(HALF_PI * rise * rise);
    }
    this->rest.resize(spectra.size());
    std::vector<std::vector<float>> sound;
    std::vector<float> block(*size);
    for(size_t channel = 0; channel < spectra.size(); channel++)
    {
        GetTransform(*size).Join(spectra[channel], block);
        std::vector<float>& last = this->rest[channel];
        std::vector<float>& samples = sound.emplace_back(count);
        if(count > 0)
        {
            // Both halves are centered on the place where the blocks meet. What lies beside the slope belongs to one of them.
            const size_t flatBefore = (lastHalf - slope) / 2;
            const size_t skipped = (half - slope) / 2;
            std::copy_n(last.begin(), flatBefore, samples.begin());
            for(size_t index = 0; index < slope; index++)
            {
                samples[flatBefore + index] = last[flatBefore + index] * window[slope - 1 - index] + block[skipped + index] * window[index];
            }
            std::copy(block.begin() + static_cast<ptrdiff_t>(skipped + slope), block.begin() + static_cast<ptrdiff_t>(half), samples.begin() + static_cast<ptrdiff_t>(flatBefore + slope));
        }
        last.assign(block.begin() + static_cast<ptrdiff_t>(half), block.end());
    }
    for(size_t index = 0; index < count; index++)
    {
        for(const size_t channel : this->order)
        {
            out.push_back(static_cast<qint32>(std::lrint(std::clamp(sound[channel][index] * (HIGHEST + 1), LOWEST, HIGHEST))));
        }
    }
}

std::vector<NVorbisDecoder::NSpectrum> NVorbisDecoder::ReadSpectra(NVorbisBits& bits, const NVorbisSetup::NMode& mode) const
{
    const size_t size = this->setup->blockSizes[mode.isLong ? 1 : 0] / 2;
    const size_t channels = this->setup->channels;
    const NVorbisSetup::NMapping& mapping = this->setup->mappings[mode.mapping];
    std::vector<NSpectrum> curves(channels, NSpectrum(size));
    std::vector<NSpectrum> spectra(channels, NSpectrum(size));
    std::vector<bool> isSilent(channels);
    for(size_t channel = 0; channel < channels; channel++)
    {
        const NVorbisFloor& floor = *this->setup->floors[mapping.parts[mapping.channelParts[channel]].floor];
        isSilent[channel] = !floor.ReadCurve(bits, this->setup->books, curves[channel]);
    }
    std::vector<bool> isEmpty = isSilent; // A channel of a pair is stored if the other one is not silent.
    for(const auto& [first, second] : mapping.pairs)
    {
        const bool isBoth = isEmpty[first] && isEmpty[second];
        isEmpty[first] = isBoth;
        isEmpty[second] = isBoth;
    }
    for(size_t part = 0; part < mapping.parts.size(); part++)
    {
        std::vector<NSpectrum*> used;
        std::vector<bool> isUsedEmpty;
        for(size_t channel = 0; channel < channels; channel++)
        {
            if(mapping.channelParts[channel] == part)
            {
                used.push_back(&spectra[channel]);
                isUsedEmpty.push_back(isEmpty[channel]);
            }
        }
        ReadResidue(bits, this->setup->residues[mapping.parts[part].residue], used, isUsedEmpty);
    }
    // The second channel of a pair is stored as the difference.
    for(size_t pair = mapping.pairs.size(); pair > 0; pair--)
    {
        NSpectrum& sizes = spectra[mapping.pairs[pair - 1].first];
        NSpectrum& angles = spectra[mapping.pairs[pair - 1].second];
        for(size_t index = 0; index < size; index++)
        {
            const float value = sizes[index];
            const float angle = angles[index];
            const float other = (value > 0) == (angle > 0) ? value - angle : value + angle;
            sizes[index] = angle > 0 ? value : other;
            angles[index] = angle > 0 ? other : value;
        }
    }
    for(size_t channel = 0; channel < channels; channel++)
    {
        for(size_t index = 0; index < size; index++)
        {
            spectra[channel][index] = isSilent[channel] ? 0 : spectra[channel][index] * curves[channel][index];
        }
    }
    return spectra;
}

void NVorbisDecoder::ReadResidue(NVorbisBits& bits, const NVorbisSetup::NResidue& residue, const std::vector<NSpectrum*>& spectra, const std::vector<bool>& isSilent) const
{
    constexpr quint32 MIXED = 2;
    const bool isAllSilent = std::ranges::find(isSilent, false) == isSilent.end();
    if(isAllSilent)
    {
        return;
    }
    if(residue.kind != MIXED)
    {
        ReadParts(bits, residue, spectra, isSilent);
        return;
    }
    // One value of each channel in turn
    const size_t size = spectra.front()->size();
    NSpectrum mixed(size * spectra.size());
    ReadParts(bits, residue, { &mixed }, { false });
    for(size_t index = 0; index < mixed.size(); index++)
    {
        (*spectra[index % spectra.size()])[index / spectra.size()] = mixed[index];
    }
}

void NVorbisDecoder::ReadParts(NVorbisBits& bits, const NVorbisSetup::NResidue& residue, const std::vector<NSpectrum*>& spectra, const std::vector<bool>& isSilent) const
{
    const size_t size = spectra.front()->size();
    const size_t start = std::min(residue.start, size);
    const size_t end = std::min(residue.end, size);
    const size_t partCount = (end - start) / residue.partSize;
    const NVorbisBook& kindBook = this->setup->books[residue.kindBook];
    const size_t kindsInCode = kindBook.GetSize();
    std::vector<std::vector<size_t>> kinds(spectra.size(), std::vector<size_t>(partCount + kindsInCode));
    for(size_t pass = 0; pass < NVorbisSetup::NResidue::PASS_COUNT; pass++)
    {
        for(size_t part = 0; part < partCount;)
        {
            for(size_t channel = 0; channel < spectra.size() && pass == 0; channel++)
            {
                if(!isSilent[channel])
                {
                    size_t code = kindBook.Read(bits);
                    if(code == NPrefixCode::NO_SYMBOL || bits.IsPastEnd())
                    {
                        return;
                    }
                    for(size_t index = kindsInCode; index > 0; index--)
                    {
                        kinds[channel][part + index - 1] = code % residue.kinds.size();
                        code /= residue.kinds.size();
                    }
                }
            }
            for(size_t index = 0; index < kindsInCode && part < partCount; index++, part++)
            {
                for(size_t channel = 0; channel < spectra.size(); channel++)
                {
                    const std::optional<size_t>& book = residue.kinds[kinds[channel][part]].books[pass];
                    if(isSilent[channel] || !book)
                    {
                        continue;
                    }
                    const NVorbisBook& values = this->setup->books[*book];
                    const std::span<float> target = std::span(*spectra[channel]).subspan(start + part * residue.partSize, residue.partSize);
                    const size_t codeCount = target.size() / values.GetSize();
                    for(size_t code = 0; code < codeCount; code++)
                    {
                        const std::span<const float> found = values.ReadValues(bits);
                        if(found.empty() || bits.IsPastEnd())
                        {
                            return; // Short packets are allowed. The rest is 0.
                        }
                        for(size_t place = 0; place < found.size(); place++)
                        {
                            target[residue.kind == 0 ? code + place * codeCount : code * found.size() + place] += found[place];
                        }
                    }
                }
            }
        }
    }
}

}
