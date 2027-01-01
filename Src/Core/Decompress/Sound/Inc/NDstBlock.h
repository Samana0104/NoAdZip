#pragma once

#include <QByteArray>

namespace NoAdZip
{

// Unpacks the frames of Direct Stream Transfer, which packs the single bits of an SACD without a loss. Each frame can be unpacked
// on its own, and lasts 1/75 second.
class NDstBlock final
{
public:
    static constexpr unsigned MAX_CHANNELS = 6;

    NDstBlock() = delete;

    // Appends count bytes of each channel in turn, with the first bit at the top. Throws DAMAGED or UNSUPPORTED.
    static void Unpack(const QByteArray& packet, unsigned channels, size_t count, std::vector<quint8>& out);
};

}
