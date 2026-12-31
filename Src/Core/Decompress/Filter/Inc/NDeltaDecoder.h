#pragma once

#include "NByteSource.h"

namespace NoAdZip
{

// Data stored as differences to the byte that is distance bytes earlier (the Delta filter of 7z and xz)
class NDeltaDecoder final : public NByteSource
{
public:
    static constexpr quint32 MAX_DISTANCE = 256;

    NDeltaDecoder(NSourcePtr source, quint32 distance);

    [[nodiscard]] size_t Read(quint8* out, size_t size) override;

private:
    NSourcePtr source;
    quint32 distance;
    std::array<quint8, MAX_DISTANCE> history{};
    quint32 position = 0;
};

}
