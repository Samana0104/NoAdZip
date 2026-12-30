#pragma once

#include "NInflateDecoder.h"

namespace NoAdZip
{

// The MSZIP data of cabinet files: Deflate blocks that each begin with "CK" and can refer back to earlier blocks
class NMszipDecoder final : public NByteSource
{
public:
    explicit NMszipDecoder(NInputPtr input);

    [[nodiscard]] size_t Read(quint8* out, size_t size) override;

private:
    NInputPtr input;
    NInflateDecoder inflate;
    bool isInBlock = false;
};

}
