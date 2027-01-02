#pragma once

#include "NOodleInput.h"

namespace NoAdZip
{

// Oodle Kraken, Mermaid, Selkie and Leviathan, which many games use. There is no header with the size, so the caller should know it.
class NOodleDecoder final
{
public:
    NOodleDecoder() = delete;

    // Throws DAMAGED if the data does not give exactly size bytes.
    [[nodiscard]] static std::vector<quint8> Unpack(std::span<const quint8> packed, size_t size);
    // For data whose size is lost. Only Kraken shows where it ends. Throws TOO_LARGE above maxSize.
    [[nodiscard]] static std::vector<quint8> UnpackAll(std::span<const quint8> packed, size_t maxSize);

private:
    struct NHeader
    {
        quint8 kind = 0;
        bool isStored = false;
        bool isRestart = false; // Nothing before this block is repeated.
        bool hasChecksums = false;
    };

    [[nodiscard]] static NHeader ReadHeader(NOodleInput& input);
    // Returns where the block ends. This is less than end only if isEndKnown is false.
    [[nodiscard]] static size_t UnpackBlock(NOodleInput& input, const NHeader& header, quint8* data, size_t start, size_t position, size_t end, bool isEndKnown);
};

}
