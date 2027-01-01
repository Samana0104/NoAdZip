#pragma once

#include "NByteSource.h"
#include "NBzip2Block.h"
#include "NInputBuffer.h"

namespace NoAdZip
{

enum class NBzip2Kind
{
    STANDARD,
    ALZ, // the variant in ALZ files: other markers, no checksums
    NSIS // the same with one byte as a marker
};

// BZip2, one block at a time. Files made of several joined BZip2 streams are supported.
class NBzip2Decoder final : public NByteSource
{
public:
    explicit NBzip2Decoder(NInputPtr input, NBzip2Kind kind = NBzip2Kind::STANDARD);

    [[nodiscard]] size_t Read(quint8* out, size_t size) override;

private:
    // Fills output with the next block. Returns false at the end.
    bool DecodeNext();
    bool DecodeNextPlain();
    bool ReadStreamHeader();

    NInputPtr input;
    NMsbBitReader bits;
    NBzip2Kind kind;
    NBzip2Block block;
    std::vector<quint8> output;
    size_t readPos = 0;
    quint32 level = 0; // 0 when a stream header comes next
    quint32 streamCrc = 0;
    bool isFirstStream = true;
    bool isFinished = false;
};

}
