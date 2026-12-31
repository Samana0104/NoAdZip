#pragma once

#include "NFileReader.h"
#include "NPackedReader.h"
#include "NZpaqBlock.h"

namespace NoAdZip
{

// A ZPAQ archive that was made as a backup: files consist of fragments, which are stored only once,
// and each update adds blocks at the end. Lists the newest version of each file.
class NZpaqJournal final
{
public:
    explicit NZpaqJournal(NFileReaderPtr file);
    NZpaqJournal(const NZpaqJournal&) = delete;
    NZpaqJournal& operator=(const NZpaqJournal&) = delete;

    // True if the block belongs to such an archive.
    [[nodiscard]] static bool IsMatch(const NZpaqBlock::NSegment& segment);
    [[nodiscard]] static NArchiveReaderPtr Open(const NFileReaderPtr& file);

private:
    struct NFragment
    {
        std::array<char, 20> sha1{};
        quint32 block = 0;
        quint32 offset = 0; // in the unpacked block
        quint32 size = 0;
    };
    struct NBlock
    {
        quint64 offset = 0;
        quint64 packedSize = 0;
        quint32 firstFragment = 0;
        quint32 fragmentCount = 0;
        quint32 size = 0; // of the fragments
    };
    struct NFile
    {
        QDateTime modified;
        bool isExecutable = false;
        std::vector<quint32> fragments;
        quint64 size = 0;
    };
    // A part of the data in a block
    struct NRun
    {
        quint32 block = 0;
        quint32 offset = 0;
        quint32 size = 0;
    };
    using NData = std::vector<quint8>;
    // An unpacked block, or one that is being unpacked
    struct NKept
    {
        quint32 block = 0;
        quint64 size = 0; // protected by keptMutex, 0 while it is being unpacked
        std::mutex mutex; // for data
        std::shared_ptr<const NData> data;
    };

    void ReadBlocks();
    // Returns the position of the next block, or nothing if the archive ends here.
    [[nodiscard]] std::optional<quint64> ReadBlock(quint64 position);
    void ReadFragments(const QByteArray& table, quint32 number);
    void ReadFiles(const QByteArray& table);
    void AddFiles(NPackedReader& reader, const std::shared_ptr<NZpaqJournal>& self);
    [[nodiscard]] quint64 GetMemory() const;
    [[nodiscard]] std::shared_ptr<const NData> GetData(quint32 index);
    [[nodiscard]] std::shared_ptr<const NData> Unpack(const NBlock& block) const;

    NFileReaderPtr file;
    std::vector<NBlock> blocks;
    std::vector<NFragment> fragments = std::vector<NFragment>(1); // their numbers start at 1
    std::map<QByteArray, NFile> files;
    quint64 dataPos = 0; // where the next block with fragments is
    std::optional<NArchiveError> listError;

    std::mutex keptMutex;
    std::deque<std::shared_ptr<NKept>> kept; // the blocks that were used last, the newest first
    quint64 keptSize = 0;
};

}
