#pragma once

#include <QtTypes>

namespace NoAdZip
{

// The arithmetic decoder of JBIG2, which learns how likely each bit is
class NMqDecoder final
{
public:
    // What is known about the next bit in one situation
    struct NContext
    {
        quint8 state = 0;
        quint8 likely = 0;
    };

    explicit NMqDecoder(std::span<const quint8> data);

    // Throws DAMAGED long after the end of the data.
    [[nodiscard]] quint8 Decode(NContext& context);

private:
    void ReadByte();
    void Shift();

    std::span<const quint8> data;
    size_t pos = 0;
    quint32 code = 0;
    quint32 interval = 0;
    unsigned left = 0;  // bits until the next byte
    size_t overrun = 0; // bytes after the end
};

// Reads numbers with the same decoder.
class NMqNumbers final
{
public:
    // Returns nothing for the mark that stands for the end of a list.
    [[nodiscard]] std::optional<qint64> Decode(NMqDecoder& decoder);

private:
    std::array<NMqDecoder::NContext, 512> contexts{};
};

}
