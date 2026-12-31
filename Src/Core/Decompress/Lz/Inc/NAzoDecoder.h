#pragma once

#include "NAzoRange.h"
#include "NInputBuffer.h"

namespace NoAdZip
{

// AZO, the method that only EGG archives use. Based on EggDotNet (see Licenses).
// Blocks do not depend on each other: matches do not cross them, and the model starts new.
class NAzoDecoder final : public NByteSource
{
public:
    explicit NAzoDecoder(NInputPtr input);
    ~NAzoDecoder() override;

    [[nodiscard]] size_t Read(quint8* out, size_t size) override;

private:
    struct NModel;

    // Fills output with the next block. Returns false at the end.
    bool DecodeNext();
    void DecodeBlock(const QByteArray& packed);

    NInputPtr input;
    std::unique_ptr<NModel> model;
    std::vector<quint8> output;
    size_t readPos = 0;
    bool isStarted = false;
};

}
