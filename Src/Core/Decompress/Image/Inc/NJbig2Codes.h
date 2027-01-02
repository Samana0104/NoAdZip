#pragma once

#include <QtTypes>

namespace NoAdZip
{

// Reads bits for the parts of JBIG2 that use Huffman codes. Past the end it throws DAMAGED.
class NJbig2Bits final
{
public:
    explicit NJbig2Bits(std::span<const quint8> data);

    [[nodiscard]] quint32 Read(unsigned size); // up to 32
    void Align();
    void Skip(size_t size); // whole bytes
    [[nodiscard]] std::span<const quint8> GetRest() const;

private:
    std::span<const quint8> data;
    size_t bitPos = 0;
};

// A table of Huffman codes, each of which stands for a range of numbers
class NJbig2Codes final
{
public:
    struct NLine
    {
        enum class NKind : quint8
        {
            PLAIN,
            BELOW, // the bits after the code go down from the first number
            END
        };

        qint64 first = 0;
        quint8 codeBits = 0;
        quint8 rangeBits = 0;
        NKind kind = NKind::PLAIN;
    };

    static constexpr size_t STANDARD_COUNT = 15;

    // Throws DAMAGED if the codes do not fit together.
    explicit NJbig2Codes(std::vector<NLine> lines);

    // number: 1 to 15, as in the standard
    [[nodiscard]] static const NJbig2Codes& GetStandard(size_t number);
    // A table that is part of the file
    [[nodiscard]] static NJbig2Codes Read(std::span<const quint8> data);

    // Returns nothing for the mark that stands for the end of a list.
    [[nodiscard]] std::optional<qint64> Decode(NJbig2Bits& bits) const;

private:
    struct NCode
    {
        quint32 code = 0;
        size_t line = 0;
    };

    std::vector<NLine> lines;
    std::vector<std::vector<NCode>> codes; // by their size, in order
};

}
