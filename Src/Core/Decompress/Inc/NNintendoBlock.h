#pragma once

#include <QtTypes>

namespace NoAdZip
{

// The compression that the Game Boy Advance, DS, and 3DS have in common (LZ10, LZ11), and the one for programs, which is
// unpacked from the end to the start.
class NNintendoBlock final
{
public:
    NNintendoBlock() = delete;

    static constexpr size_t HEADER_SIZE = 8; // or less

    // The size of the unpacked data if data starts like LZ10 or LZ11. This alone does not prove much.
    [[nodiscard]] static std::optional<size_t> GetSize(std::span<const quint8> head);
    // Checks all of the data without unpacking it, because there is no real mark for packed files.
    [[nodiscard]] static bool IsPacked(std::span<const quint8> packed);
    // Unpacks the first bytes, up to maxSize. Throws DAMAGED.
    [[nodiscard]] static std::vector<quint8> Unpack(std::span<const quint8> packed, size_t maxSize);

    static constexpr size_t FOOTER_SIZE = 8;

    // The size of the unpacked program if the end of it looks packed. fileSize: with the footer
    [[nodiscard]] static std::optional<size_t> GetBackwardSize(std::span<const quint8> footer, size_t fileSize);
    // Throws DAMAGED.
    [[nodiscard]] static std::vector<quint8> UnpackBackward(std::span<const quint8> packed);
};

}
