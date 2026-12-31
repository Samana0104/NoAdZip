#pragma once

#include "NBlockSource.h"
#include "NBzip2Block.h"
#include "NFileReader.h"
#include "NStreamSplitter.h"

namespace NoAdZip
{

// Unpacks the blocks of a BZip2 file on several threads.
//
// The blocks can start at any bit, and nothing tells where. Each one starts with a number of 48 bits, so this searches
// for that number. It can also appear by chance inside a block, so the blocks are checked in order afterwards:
// each one has to start where the one before it ends.
class NBzip2Splitter final
{
public:
    NBzip2Splitter(NFileReaderPtr file, const NPackedRange& range);

    [[nodiscard]] static NSourcePtr Open(const NFileReaderPtr& file, const NPackedRange& range);

private:
    // A place where a block can start
    struct NMark
    {
        quint64 bitOffset = 0;
        bool isEnd = false; // the end of a stream instead of a block
    };
    struct NResult
    {
        NBlockSource::NBlock data;
        quint32 crc = 0;
        quint64 endBit = 0;
        std::exception_ptr error;
    };
    // Decoders that no thread uses right now. They have large buffers, which are not worth making again for each block.
    struct NPool
    {
        std::mutex mutex;
        std::vector<std::unique_ptr<NBzip2Block>> decoders;
    };
    // The state of the check, used only by the thread of the reader
    struct NChain
    {
        quint64 expectedBit = 0; // where the next block starts
        quint32 streamCrc = 0;
        bool isFinished = false;
    };

    [[nodiscard]] NBlockSource::NWork MakeNext();
    // Returns nullopt at the end of the file.
    [[nodiscard]] std::optional<NMark> FindMark();
    [[nodiscard]] static NResult Decode(NPool& pool, NSourcePtr source, unsigned startBit);
    [[nodiscard]] static NBlockSource::NBlock CheckBlock(NPool& pool, NChain& chain, NResult& result, quint64 startBit, const NFileReaderPtr& file, const NPackedRange& range);
    static void CheckEnd(NChain& chain, quint64 startBit, const QByteArray& data);

    NFileReaderPtr file;
    NPackedRange range;
    std::shared_ptr<NChain> chain;
    std::shared_ptr<NPool> pool;
    QByteArray buffer; // starts with the byte in which the current block starts
    quint64 bufferOffset = 0;
    quint64 searchOffset = 0;
    std::optional<NMark> mark; // the block that comes next
    bool isAtEnd = false;
};

}
