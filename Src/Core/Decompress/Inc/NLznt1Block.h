#pragma once

#include <QtTypes>

namespace NoAdZip
{

// LZNT1 ([MS-XCA]), which NTFS uses for packed files
class NLznt1Block final
{
public:
    NLznt1Block() = delete;

    // Fills out, with zeros if there is less data.
    static void Unpack(std::span<const quint8> packed, std::span<quint8> out);
};

}
