#pragma once

#include "NLzmaDecoder.h"

namespace NoAdZip
{

// LZMA2: LZMA split into chunks, with uncompressed chunks for data that does not get smaller
class NLzma2Decoder final : public NLzmaDecoder
{
public:
    // isPart: the data stops at the end of the input, without the end marker.
    NLzma2Decoder(NInputPtr input, quint32 dictionarySize, bool isPart = false);

    // Dictionary size from the property byte of LZMA2. Throws DAMAGED for values that are not allowed.
    [[nodiscard]] static quint32 GetDictionarySize(quint8 property);

protected:
    void Decode() override;

private:
    void ReadChunkHeader();

    size_t chunkSize = 0; // unpacked bytes left in the chunk
    bool isChunkPacked = false;
    quint64 chunkEnd = 0; // offset of the next chunk in the input
    bool needsDictionary = true;
    bool needsProps = true;
    bool isPart = false;
};

}
