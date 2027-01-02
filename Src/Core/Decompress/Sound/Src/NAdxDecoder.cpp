#include "NAdxDecoder.h"

#include <QtEndian>

namespace NoAdZip
{

NAdxDecoder::NAdxDecoder(const NOptions& options)
    : options(options)
    , guess(MakeGuess(options.cutoff, options.rate))
    , last(options.channels)
{
}

NAdxDecoder::NGuess NAdxDecoder::MakeGuess(quint16 cutoff, quint32 rate)
{
    constexpr double FIRST_SCALE = 8192;
    constexpr double SECOND_SCALE = -4096;
    const double turn = std::cos(2 * std::numbers::pi * cutoff / std::max(rate, 1U));
    const double high = std::numbers::sqrt2 - turn;
    const double low = std::numbers::sqrt2 - 1;
    const double part = (high - std::sqrt((high + low) * (high - low))) / low;
    return { static_cast<int>(part * FIRST_SCALE), static_cast<int>(part * part * SECOND_SCALE) };
}

quint32 NAdxDecoder::GetCount(size_t partSize)
{
    return static_cast<quint32>(partSize - HEAD_SIZE) * 2;
}

void NAdxDecoder::Decode(std::span<const quint8> packet, NSampleSource::NSamples& out)
{
    constexpr std::array<NGuess, 8> GUESSES{ { { 0, 0 }, { 0x0F00, 0 }, { 0x1CC0, -0x0D00 }, { 0x1880, -0x0DC0 }, {}, {}, {}, {} } };
    constexpr quint16 SIZE_MASK = 0x1FFF;
    constexpr unsigned GUESS_SHIFT = 13;
    constexpr unsigned CODE_SHIFT = 28;
    const size_t start = out.size();
    const quint32 count = GetCount(this->options.partSize);
    out.resize(start + size_t{ count } * this->options.channels);
    for(unsigned channel = 0; channel < this->options.channels && packet.size() >= (channel + 1) * this->options.partSize; channel++)
    {
        const std::span<const quint8> part = packet.subspan(channel * this->options.partSize, this->options.partSize);
        const quint16 head = qFromBigEndian<quint16>(part.data());
        const auto& [first, second] = this->options.kind == NKind::FIXED ? GUESSES[head >> GUESS_SHIFT] : this->guess;
        const int size = this->options.kind == NKind::POWERS ? 1 << (GUESS_BITS - std::min<int>(head, GUESS_BITS)) : (this->options.kind == NKind::FIXED ? head & SIZE_MASK : static_cast<qint16>(head)) + 1;
        auto& [newer, older] = this->last[channel];
        for(size_t index = 0; index < count; index++)
        {
            const quint32 both = part[HEAD_SIZE + index / 2];
            const int code = static_cast<qint32>((index % 2 == 0 ? both >> 4 : both & 0xF) << CODE_SHIFT) >> CODE_SHIFT;
            const int guessed = this->options.isOld ? (first * newer >> GUESS_BITS) + (second * older >> GUESS_BITS) : (first * newer + second * older) >> GUESS_BITS;
            const int sample = std::clamp<int>(code * size + guessed, std::numeric_limits<qint16>::min(), std::numeric_limits<qint16>::max());
            older = newer;
            newer = sample;
            out[start + index * this->options.channels + channel] = sample;
        }
    }
}

}
