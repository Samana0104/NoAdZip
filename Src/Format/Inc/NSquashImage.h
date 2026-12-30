#pragma once

#include "NBlockSource.h"
#include "NFileReader.h"

namespace NoAdZip
{

// The end of a file, or a whole small file. Several files share one packed block (a fragment).
struct NSquashTail
{
    quint32 fragment = 0;
    quint32 offset = 0; // in the unpacked fragment
    size_t size = 0;
};

// Where the data of a file is
struct NSquashFile
{
    struct NPart
    {
        quint64 offset = 0;
        quint32 sizeField = 0; // the packed size and a flag, 0 for a block of zeros
        size_t size = 0;
    };

    std::vector<NPart> blocks;
    std::optional<NSquashTail> tail;
};

// Reads the blocks of a SquashFS image. Safe to use from several threads.
class NSquashImage final
{
public:
    using NBlock = NBlockSource::NBlock;

    static constexpr quint32 MAGIC = 0x73717368;

    NSquashImage(NFileReaderPtr file, quint64 start);
    NSquashImage(const NSquashImage&) = delete;
    NSquashImage& operator=(const NSquashImage&) = delete;

    // Returns where the image starts, which is not 0 in AppImage programs.
    [[nodiscard]] static std::optional<quint64> Find(const NFileReader& file);

    [[nodiscard]] quint32 GetBlockSize() const;
    [[nodiscard]] quint64 GetInodeTable() const;
    [[nodiscard]] quint64 GetDirectoryTable() const;
    [[nodiscard]] quint64 GetRootInode() const;

    // Reads a block of metadata. Returns its data and the offset of the next one.
    [[nodiscard]] std::pair<NBlock, quint64> ReadMetadata(quint64 offset) const;
    // Reads the table that tells where the fragments are.
    void ReadFragmentTable();

    [[nodiscard]] static NSourcePtr OpenFile(const std::shared_ptr<const NSquashImage>& image, NSquashFile file);

private:
    enum class NMethod : quint16
    {
        ZLIB = 1,
        LZMA = 2,
        LZO = 3,
        XZ = 4,
        LZ4 = 5,
        ZSTD = 6
    };
    struct NFragment
    {
        std::mutex mutex;
        std::optional<NBlock> data;
    };
    using NFragmentPtr = std::shared_ptr<NFragment>;
    struct NFragmentPlace
    {
        quint64 offset = 0;
        quint32 sizeField = 0;
    };

    [[nodiscard]] NBlock Unpack(const QByteArray& packed, size_t maxSize) const;
    [[nodiscard]] NBlock ReadData(quint64 offset, quint32 sizeField, size_t maxSize) const;
    [[nodiscard]] NBlock ReadTail(const NSquashTail& tail) const;
    // Keeps the fragments that were used last, because files next to each other share them.
    [[nodiscard]] NFragmentPtr GetFragment(quint32 index) const;

    NFileReaderPtr file;
    quint64 start = 0;
    quint64 endOffset = 0;
    quint32 blockSize = 0;
    NMethod method = NMethod::ZLIB;
    quint64 rootInode = 0;
    quint64 inodeTable = 0;
    quint64 directoryTable = 0;
    quint64 fragmentTable = 0;
    quint32 fragmentCount = 0;
    std::vector<NFragmentPlace> fragments;

    mutable std::mutex cacheMutex; // guards everything below
    mutable std::deque<std::pair<quint32, NFragmentPtr>> cache;
};

}
