#pragma once

#include "NByteSource.h"

namespace NoAdZip
{

// A piece of a stream that can be unpacked on its own
struct NStreamPart
{
    std::function<NSourcePtr()> open; // may be called on another thread
    quint64 size = 0;                 // of the unpacked data
    std::optional<quint32> crc;
};

// Joins parts to one stream, and checks the size and CRC-32 of each.
class NJoinedSource final : public NByteSource
{
public:
    explicit NJoinedSource(std::vector<NStreamPart> parts);
    ~NJoinedSource() override;

    // Unpacks the parts on several threads if they are small enough.
    [[nodiscard]] static NSourcePtr OpenParallel(std::vector<NStreamPart> parts);

    [[nodiscard]] size_t Read(quint8* out, size_t size) override;

private:
    struct NOpenPart;

    std::vector<NStreamPart> parts;
    size_t index = 0;
    std::unique_ptr<NOpenPart> current;
};

}
