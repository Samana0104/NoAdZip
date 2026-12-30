#pragma once

#include "NRarDecoder.h"

namespace NoAdZip
{

// The data of one file in a RAR archive, after the filters
class NRarFilterSource final : public NByteSource
{
public:
    // The decoder has been told about the file.
    explicit NRarFilterSource(NRarDecoder& decoder);

    [[nodiscard]] size_t Read(quint8* out, size_t size) override;

private:
    // Collects the rest of the part that the next filter changes, and changes it.
    void ReadFiltered();
    void ReadPart(std::span<quint8> out);

    NRarDecoder& decoder;
    quint64 position = 0; // of the decoder in the file
    std::vector<quint8> block;
    size_t blockPos = 0;
};

}
