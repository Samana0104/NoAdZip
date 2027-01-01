#pragma once

#include "NOpusCoder.h"

namespace NoAdZip
{

// Reads the numbers of a packet. Behind its end, there are zeros.
class NOpusReader final : public NOpusCoder
{
public:
    explicit NOpusReader(std::span<const quint8> bytes);

    [[nodiscard]] bool IsWriting() const override;
    [[nodiscard]] quint32 Find(quint32 total, quint32 start) override;
    void Take(quint32 start, quint32 end, quint32 total) override;
    quint32 CodeBits(quint32 value, unsigned count) override;

    // Cuts bytes off at the end, which are something else.
    void Shorten(size_t count);

private:
    [[nodiscard]] quint32 ReadByte();
    void Fill();

    std::span<const quint8> bytes;
    size_t pos = 0;
    size_t endPos = 0; // bytes that are read from the end
    quint64 endBits = 0;
    unsigned endCount = 0;
    quint32 value = 0; // the distance to the end of the range
    quint32 last = 0;  // the last byte. Some of its bits are still needed.
    quint32 step = 1;  // the size of a place
};

}
