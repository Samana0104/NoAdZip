#pragma once

#include <QByteArray>

#include "NByteSource.h"

namespace NoAdZip
{

// Buffers the packed data for a decoder.
//
// After Fill there are at least MIN_AVAILABLE readable bytes at pos, so decoder loops do not check every byte.
// Past the real end of the data those bytes are zero. Decoders may read a little too far and then call CheckEnd.
class NInputBuffer final
{
public:
    static constexpr size_t MIN_AVAILABLE = 64;

    explicit NInputBuffer(NSourcePtr source);
    NInputBuffer(const NInputBuffer&) = delete;
    NInputBuffer& operator=(const NInputBuffer&) = delete;

    inline void Fill()
    {
        if(this->end - this->pos < static_cast<ptrdiff_t>(MIN_AVAILABLE)) [[unlikely]]
        {
            Refill();
        }
    }
    // Throws DAMAGED if more bytes were used than there are.
    void CheckEnd() const;
    [[nodiscard]] bool IsAtEnd();

    // Checked reads for headers. They throw DAMAGED at the end of the data.
    [[nodiscard]] quint8 ReadU8();
    [[nodiscard]] quint16 ReadLe16();
    [[nodiscard]] quint32 ReadLe32();
    [[nodiscard]] quint64 ReadLe64();
    [[nodiscard]] quint32 ReadBe32();
    void ReadExact(quint8* out, size_t size);
    // Reads what is there, up to size bytes. Returns 0 at the end.
    [[nodiscard]] size_t ReadSome(quint8* out, size_t size);
    void Skip(quint64 size);
    [[nodiscard]] QByteArray ReadBytes(size_t size);

    // Number of bytes used since the start
    [[nodiscard]] inline quint64 GetOffset() const
    {
        return this->bufferOffset + static_cast<quint64>(this->pos - this->buffer.get()) - KEPT_SIZE;
    }

    const quint8* pos = nullptr;
    const quint8* end = nullptr; // end of the real data in the buffer

private:
    static constexpr size_t KEPT_SIZE = 16; // used bytes that stay before pos, because bit readers give bytes back

    void Refill();

    NSourcePtr source;
    std::unique_ptr<quint8[]> buffer;
    quint64 bufferOffset = 0; // offset of the first byte that Refill put into the buffer
    bool isSourceEnd = false;
};

using NInputPtr = std::shared_ptr<NInputBuffer>;

// Gives a decoder its own buffer over a source.
[[nodiscard]] NInputPtr MakeInput(NSourcePtr source);

}
