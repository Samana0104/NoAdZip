#pragma once

#include <QByteArray>

#include "NSampleSource.h"

namespace NoAdZip
{

// Unpacks the frames of True Audio. Each frame can be unpacked on its own.
class NTtaBlock final
{
public:
    static constexpr unsigned MAX_CHANNELS = 16;

    using NKey = std::array<qint8, 8>; // zero without a password

    NTtaBlock() = delete;

    [[nodiscard]] static NKey MakeKey(const QByteArray& password);
    // Appends the samples. packed: without the checksum at the end. count: of samples in each channel. Throws DAMAGED.
    static void Unpack(const QByteArray& packed, const NSoundFormat& format, const NKey& key, size_t count, NSampleSource::NSamples& out);
};

}
