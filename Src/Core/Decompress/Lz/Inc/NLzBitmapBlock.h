#pragma once

#include <QtTypes>

namespace NoAdZip
{

// LZBITMAP of Apple. Each group of 8 bytes has one bit for each byte: new, or the same as a little further back.
class NLzBitmapBlock final
{
public:
    NLzBitmapBlock() = delete;

    // Fills out completely. Throws DAMAGED if there is less data.
    static void Unpack(std::span<const quint8> packed, std::span<quint8> out);
};

}
