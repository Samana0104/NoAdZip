#pragma once

#include "NPrefixCode.h"
#include "NVorbisBits.h"

namespace NoAdZip
{

// A book of Vorbis. Its codes stand for single numbers, or for several values at once.
class NVorbisBook final
{
public:
    // Reads it from the setup of a stream. Throws DAMAGED, or UNSUPPORTED if it is too large.
    explicit NVorbisBook(NVorbisBits& bits);

    // Returns the number of an entry, or NPrefixCode::NO_SYMBOL.
    [[nodiscard]] quint32 Read(NVorbisBits& bits) const;
    // The same for its values, or empty
    [[nodiscard]] std::span<const float> ReadValues(NVorbisBits& bits) const;
    [[nodiscard]] size_t GetSize() const; // values for a code
    [[nodiscard]] size_t GetCount() const;
    [[nodiscard]] bool HasValues() const;

    // Gives each entry the first code that is free. Returns them with their bits at the top, or nothing if some codes would be
    // missing or left.
    // lengths: 0 for entries without a code
    [[nodiscard]] static std::vector<quint32> MakeCodes(std::span<const quint8> lengths);

private:
    void ReadLengths(NVorbisBits& bits);
    void ReadTable(NVorbisBits& bits);

    size_t size = 0;
    std::vector<quint8> lengths;
    NPrefixCode code;
    std::optional<quint32> only; // the entry, if there is just one
    std::vector<float> values;
};

}
