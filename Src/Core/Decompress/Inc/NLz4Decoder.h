#pragma once

#include "NInputBuffer.h"
#include "NWindowDecoder.h"
#include "NXxHash.h"

namespace NoAdZip
{

// LZ4 frames, including the old format of the Linux kernel. Joined frames are supported.
class NLz4Decoder final : public NWindowDecoder
{
public:
    static constexpr quint32 MAGIC = 0x184D2204;
    static constexpr quint32 LEGACY_MAGIC = 0x184C2102;

    explicit NLz4Decoder(NInputPtr input);

    // Unpacks a single block without a frame. Throws DAMAGED if there are more than maxSize bytes.
    // hasPadding: packed has other bytes at its end, which start when maxSize bytes are unpacked
    [[nodiscard]] static std::vector<quint8> UnpackBlock(std::span<const quint8> packed, size_t maxSize, bool hasPadding = false);

protected:
    void Decode() override;

private:
    enum class NFrameKind
    {
        NONE,
        STANDARD,
        LEGACY
    };

    void ReadFrameHeader();
    void ReadStandardHeader();
    void ReadBlock(size_t packedSize, bool isPacked);
    // Matches can reach back to start. The buffers need some room behind their ends. Returns the end of the output.
    [[nodiscard]] static quint8* DecodeBlock(const quint8* start, quint8* out, const quint8* outEnd, std::span<const quint8> packed, bool hasPadding = false);

    NInputPtr input;
    NFrameKind frame = NFrameKind::NONE;
    bool isFirstFrame = true;
    bool hasBlockChecksum = false;
    bool hasContentChecksum = false;
    size_t maxBlockSize = 0;
    quint32 pendingMagic = 0; // read while looking for the next block of a legacy frame
    std::vector<quint8> packed;
    NXxHash32 contentHash;
};

}
