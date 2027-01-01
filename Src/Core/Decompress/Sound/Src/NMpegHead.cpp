#include "NMpegHead.h"

namespace NoAdZip
{

namespace
{

constexpr std::array<quint32, 3> RATES{ 44100, 48000, 32000 };

// For the layers of version 1, and the ones of the others
constexpr std::array<std::array<quint16, 15>, 5> BITRATES{ {
    { 0, 32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448 },
    { 0, 32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384 },
    { 0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320 },
    { 0, 32, 48, 56, 64, 80, 96, 112, 128, 144, 160, 176, 192, 224, 256 },
    { 0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160 },
} };

}

std::optional<NMpegHead> NMpegHead::Read(std::span<const quint8> data)
{
    constexpr quint8 ALL_ONES = 0xFF;
    constexpr quint8 TOP_BITS = 0xE0;
    constexpr quint8 UNKNOWN = 1;
    constexpr quint8 BAD_RATE = 3;
    constexpr quint8 BAD_BITRATE = 15;
    if(data.size() < SIZE || data[0] != ALL_ONES || (data[1] & TOP_BITS) != TOP_BITS)
    {
        return std::nullopt;
    }
    const quint8 version = data[1] >> 3 & 3;
    const quint8 layer = data[1] >> 1 & 3;
    NMpegHead head;
    head.version = version == 3 ? 1 : version == 2 ? 2
                                                   : 3;
    head.layer = 4 - layer;
    head.hasCrc = (data[1] & 1) == 0;
    head.bitrateIndex = data[2] >> 4;
    head.rateIndex = data[2] >> 2 & 3;
    head.hasPadding = (data[2] & 2) != 0;
    head.mode = static_cast<NMode>(data[3] >> 6);
    head.modeDetails = data[3] >> 4 & 3;
    const bool isValid = version != UNKNOWN && layer != 0 && head.bitrateIndex != 0 && head.bitrateIndex != BAD_BITRATE && head.rateIndex != BAD_RATE && (head.version != 3 || head.layer == 3);
    return isValid ? std::optional(head) : std::nullopt;
}

std::array<quint8, NMpegHead::SIZE> NMpegHead::Store() const
{
    constexpr quint8 TOP_BITS = 0xE0;
    constexpr quint8 IS_ORIGINAL = 4;
    const quint8 versionCode = this->version == 1 ? 3 : this->version == 2 ? 2
                                                                           : 0;
    return { 0xFF, static_cast<quint8>(TOP_BITS | versionCode << 3 | (4 - this->layer) << 1 | (this->hasCrc ? 0 : 1)), static_cast<quint8>(this->bitrateIndex << 4 | this->rateIndex << 2 | (this->hasPadding ? 2 : 0)), static_cast<quint8>(this->mode << 6 | this->modeDetails << 4 | IS_ORIGINAL) };
}

std::optional<NMpegHead> NMpegHead::Find(quint32 rate)
{
    for(quint8 version = 1; version <= 3; version++)
    {
        for(quint8 index = 0; index < RATES.size(); index++)
        {
            NMpegHead head;
            head.version = version;
            head.rateIndex = index;
            if(head.GetRate() == rate)
            {
                return head;
            }
        }
    }
    return std::nullopt;
}

quint32 NMpegHead::GetRate() const
{
    return RATES[this->rateIndex] >> (this->version - 1);
}

quint32 NMpegHead::GetBitrate() const
{
    constexpr size_t LATER_LAYER_1 = 3;
    constexpr size_t LATER_OTHERS = 4;
    const size_t table = this->version == 1 ? this->layer - size_t{ 1 } : this->layer == 1 ? LATER_LAYER_1
                                                                                           : LATER_OTHERS;
    return BITRATES[table][this->bitrateIndex];
}

size_t NMpegHead::GetFrameSize() const
{
    constexpr size_t BITS = 1000 / 8;
    constexpr size_t UNIT = 4; // of layer 1
    size_t size = GetCount() * BITS * GetBitrate() / GetRate();
    if(this->layer == 1)
    {
        size = size / UNIT * UNIT + (this->hasPadding ? UNIT : 0);
    }
    else
    {
        size += this->hasPadding ? 1 : 0;
    }
    return size;
}

quint32 NMpegHead::GetCount() const
{
    constexpr quint32 SHORT = 384;
    constexpr quint32 USUAL = 1152;
    return this->layer == 1 ? SHORT : this->layer == 3 && this->version > 1 ? USUAL / 2
                                                                            : USUAL;
}

unsigned NMpegHead::GetChannels() const
{
    return this->mode == MONO ? 1 : 2;
}

size_t NMpegHead::GetGranules() const
{
    return this->version == 1 ? 2 : 1;
}

size_t NMpegHead::GetSideSize() const
{
    constexpr size_t MONO_SIZE = 17;
    constexpr size_t STEREO_SIZE = 32;
    constexpr size_t LATER_MONO_SIZE = 9;
    const bool isMono = this->mode == MONO;
    return this->version == 1 ? (isMono ? MONO_SIZE : STEREO_SIZE) : (isMono ? LATER_MONO_SIZE : MONO_SIZE);
}

size_t NMpegHead::GetTableIndex() const
{
    // The first two rates of version 2.5 share their bands.
    static constexpr std::array<std::array<quint8, 3>, 3> PLACES{ { { 5, 6, 7 }, { 2, 3, 4 }, { 0, 0, 1 } } };
    return PLACES[this->version - size_t{ 1 }][this->rateIndex];
}

bool NMpegHead::IsSameStream(const NMpegHead& other) const
{
    return this->version == other.version && this->layer == other.layer && this->rateIndex == other.rateIndex;
}

}
