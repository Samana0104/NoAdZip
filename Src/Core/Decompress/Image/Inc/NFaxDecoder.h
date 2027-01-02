#pragma once

#include <QtTypes>

namespace NoAdZip
{

// Pictures with black and white points as fax machines send them (T.4 and T.6)
class NFaxDecoder final
{
public:
    enum class NKind : quint8
    {
        ROWS,  // each row by itself (group 3)
        MIXED, // some rows only say what is different from the row above
        PAGE   // all rows do (group 4)
    };
    struct NSettings
    {
        NKind kind = NKind::PAGE;
        quint32 width = 0;
        quint32 height = 0; // 0 if the data says where the picture ends
        bool isByteAligned = false;
    };

    // Throws TOO_LARGE.
    NFaxDecoder(std::span<const quint8> data, const NSettings& settings);

    // Rows of whole bytes, in which black points are set. Damaged data ends the picture, and the rest stays white.
    [[nodiscard]] std::vector<quint8> Decode();
    // The bytes that Decode used
    [[nodiscard]] size_t GetUsed() const;

private:
    // The codes for the changes from one row to the next
    enum class NMode : quint8
    {
        PASS,
        LENGTHS,
        VERTICAL,
        END
    };

    [[nodiscard]] quint32 Peek(unsigned size) const;
    [[nodiscard]] bool SkipRowEnd();
    [[nodiscard]] bool ReadRow();
    [[nodiscard]] bool ReadChanges();
    [[nodiscard]] NMode ReadMode(int& shift);
    [[nodiscard]] std::optional<quint32> ReadLength(bool isBlack);
    void AddChange(quint32 place);

    std::span<const quint8> data;
    NSettings settings;
    size_t bitPos = 0;
    std::vector<quint32> above;   // where the color changes, starting with the first black point
    std::vector<quint32> changes; // of the current row
};

}
