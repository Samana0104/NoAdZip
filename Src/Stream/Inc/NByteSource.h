#pragma once

#include <QtTypes>

namespace NoAdZip
{

// A part of a source that was not read yet
struct NTakenPart
{
    size_t size = 0;
    // Writes size bytes to out. Can be called more than once, on any thread, and after the source is gone.
    std::function<void(quint8* out)> read;
};

// A stream of bytes read from start to end. Decoders are sources that read from another source,
// so formats build a chain: file → decoder → filter → entry.
// Every function may throw NArchiveError.
class NByteSource
{
public:
    NByteSource() = default;
    virtual ~NByteSource() = default;
    NByteSource(const NByteSource&) = delete;
    NByteSource& operator=(const NByteSource&) = delete;

    // Reads up to size bytes. Returns 0 only at the end of the data.
    [[nodiscard]] virtual size_t Read(quint8* out, size_t size) = 0;
    // Moves forward. Reads and drops the data unless the source can jump.
    virtual void Skip(quint64 size);
    // True if the data only has to be copied, so another thread would not make it faster.
    [[nodiscard]] virtual bool IsReady() const;
    // Moves forward by size bytes, or less at the end, but leaves the reading to the caller. So several threads can read at once.
    // Returns nothing if the source can not do this. Then the position stays the same.
    [[nodiscard]] virtual std::optional<NTakenPart> Take(size_t size);

    // Reads until size bytes are filled or the data ends. Returns the number of bytes read.
    [[nodiscard]] size_t ReadFully(quint8* out, size_t size);
    // Throws DAMAGED if the data ends first.
    void ReadExact(quint8* out, size_t size);
};

using NSourcePtr = std::unique_ptr<NByteSource>;

}
