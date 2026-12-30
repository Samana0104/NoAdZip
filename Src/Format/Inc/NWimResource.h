#pragma once

#include "NByteSource.h"
#include "NFileReader.h"

namespace NoAdZip
{

enum class NWimMethod
{
    NONE,
    XPRESS,
    LZX,
    LZMS
};

// Where data is in a WIM image
struct NWimResource
{
    quint64 offset = 0;
    quint64 packedSize = 0;
    quint64 size = 0;
    quint8 flags = 0;
    size_t solidIndex = 0; // the group of a solid resource. Its offset is in the unpacked data of the group.

    static constexpr quint8 FLAG_METADATA = 0x02;
    static constexpr quint8 FLAG_PACKED = 0x04;
    static constexpr quint8 FLAG_SPANNED = 0x08;
    static constexpr quint8 FLAG_SOLID = 0x10;
};

struct NWimPacking
{
    NWimMethod method = NWimMethod::NONE;
    quint32 chunkSize = 0;
};

// Several files that are packed together, for ESD files. Their data is in one or more resources, each with its own packing.
struct NWimSolid
{
    struct NChunk
    {
        quint64 offset = 0; // in the archive file
        quint64 packedSize = 0;
        quint32 size = 0;
        quint32 normalSize = 0; // the last chunk of a resource can be smaller
        NWimMethod method = NWimMethod::NONE;
    };

    std::vector<NChunk> chunks;
    quint32 maxChunkSize = 0;

    void AddResource(const NFileReader& file, const NWimResource& resource);
    [[nodiscard]] std::vector<quint8> ReadChunk(const NFileReader& file, size_t index) const;
    // Opens the unpacked data of all chunks. Several are unpacked at the same time.
    [[nodiscard]] static NSourcePtr Open(const NFileReaderPtr& file, const std::shared_ptr<const NWimSolid>& solid);
};

// Reads the data of a resource. It is packed in chunks of equal size that do not depend on each other.
class NWimSource final : public NByteSource
{
public:
    NWimSource(NFileReaderPtr file, const NWimResource& resource, const NWimPacking& packing);

    // Unpacks several chunks at the same time.
    [[nodiscard]] static NSourcePtr OpenParallel(const NFileReaderPtr& file, const NWimResource& resource, const NWimPacking& packing);

    [[nodiscard]] size_t Read(quint8* out, size_t size) override;
    void Skip(quint64 size) override;

private:
    void ReadChunk();
    // Where a chunk starts, counted from the first one
    [[nodiscard]] quint64 GetChunkOffset(quint64 index) const;

    NFileReaderPtr file;
    NWimResource resource;
    NWimPacking packing;
    quint64 chunkCount = 0;
    quint64 dataOffset = 0; // of the first chunk
    size_t offsetSize = 0;  // of an entry in the table of chunks
    quint64 position = 0;
    std::vector<quint8> chunk;
    std::optional<quint64> chunkIndex;
};

}
