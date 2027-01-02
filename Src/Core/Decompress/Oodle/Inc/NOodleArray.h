#pragma once

#include "NOodleInput.h"

namespace NoAdZip
{

// Bytes of one kind, such as all literals of a block. They are stored, packed with codes, made of runs, or cut into smaller arrays.
class NOodleArray final
{
public:
    using NBytes = std::vector<quint8>;

    NOodleArray() = delete;

    // Reads one array with its header. Throws DAMAGED if it has more than maxSize bytes.
    [[nodiscard]] static NBytes Read(NOodleInput& input, size_t maxSize);
    // Reads several arrays that share their packed data.
    [[nodiscard]] static std::vector<NBytes> ReadSeveral(NOodleInput& input, size_t count, size_t maxSize);

private:
    // depth: arrays can be inside of other ones
    [[nodiscard]] static NBytes Read(NOodleInput& input, size_t maxSize, int depth);
    [[nodiscard]] static std::vector<NBytes> ReadSeveral(NOodleInput& input, size_t count, size_t maxSize, int depth);
    static void ReadRuns(std::span<const quint8> packed, std::span<quint8> out, int depth);
    static void ReadParts(std::span<const quint8> packed, std::span<quint8> out, int depth);
};

}
