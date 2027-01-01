#pragma once

#include "NOpusCoder.h"

namespace NoAdZip
{

// Writes the numbers of a packet of Opus. A copy can try something out first.
class NOpusWriter final : public NOpusCoder
{
public:
    explicit NOpusWriter(size_t size);

    [[nodiscard]] bool IsWriting() const override;
    [[nodiscard]] quint32 Find(quint32 total, quint32 start) override;
    void Take(quint32 start, quint32 end, quint32 total) override;
    quint32 CodeBits(quint32 value, unsigned count) override;

    // Makes the packet smaller, before any bits are at its end.
    void Shrink(size_t newSize);
    // Returns the bytes of the packet.
    [[nodiscard]] std::vector<quint8> Finish();

private:
    void Shift();
    void AddByte(quint32 byte);

    std::vector<quint8> bytes;
    std::vector<quint8> endBytes; // the last one first
    quint32 low = 0;              // where the range starts
    std::optional<quint32> last;  // a byte that can still get one more
    size_t fullCount = 0;         // bytes behind it that only have ones
    quint64 endBits = 0;
    unsigned endCount = 0;
};

}
