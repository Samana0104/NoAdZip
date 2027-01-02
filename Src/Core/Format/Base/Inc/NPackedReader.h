#pragma once

#include "NArchiveError.h"
#include "NArchiveReader.h"
#include "NSparseSource.h"

namespace NoAdZip
{

// Where the data of one file is
struct NPackedFile
{
    quint64 offset = 0;          // in the unpacked stream
    std::optional<quint64> size; // in the stream. Without it, the file ends where the stream ends.
    std::optional<quint32> crc;
    std::vector<NSparsePiece> pieces; // empty for normal files
    QByteArray hash;                  // MD5, SHA-1, or SHA-256. Empty if there is none
    // Changes the data of this file only, without changing its size. The checksums are about the result.
    std::function<NSourcePtr(NByteSource& data)> filter{};
};

// The reader that all formats use. The archive is a list of packed streams, and each stream holds one or more files:
// one file in a stream for zip, many for 7z, all of them for tar.gz. Each stream is a group.
class NPackedReader final : public NArchiveReader
{
public:
    // Builds the chain of decoders for one stream. Called on several threads. May throw NArchiveError.
    using NOpenStream = std::function<NSourcePtr()>;

    // memory: what the decoders need, if it is a lot
    void AddStream(NOpenStream open, quint64 memory = 0);
    // Adds a file to the last stream. Offsets must grow.
    void AddFile(NArchiveEntry entry, NPackedFile file);
    // Adds a file that is alone in its stream.
    void AddFile(NArchiveEntry entry, std::optional<quint64> size, std::optional<quint32> crc, NOpenStream open, quint64 memory = 0);
    // Adds a directory, a link, or an empty file.
    void AddEntry(NArchiveEntry entry);
    // Turns a file that was added before into a hard link to another entry.
    void MakeHardLink(qsizetype entry, qsizetype target);

    // Makes a stream of its own for each file, for data that can be read from any place. The files must have a size.
    using NOpenPart = std::function<NSourcePtr(quint64 offset, quint64 size)>;
    void SplitStreams(const NOpenPart& openPart);

    // Unpacks one file into memory. Throws TOO_LARGE above maxSize.
    [[nodiscard]] QByteArray ReadFile(qsizetype entry, quint64 maxSize) const;

    // Drops entries that come again later with the same path. In tar and cpio archives the last one is the newest.
    void RemoveReplaced();
    // The list of entries stops here because of an error. The entries before it can still be extracted.
    void SetListError(const NArchiveError& error);

    [[nodiscard]] size_t GetGroupCount() const override;
    [[nodiscard]] quint64 GetGroupMemory() const override;
    [[nodiscard]] std::optional<NArchiveError> GetListError() const override;
    void CheckPassword() const override;
    void ReadGroup(size_t group, NEntrySink& sink) const override;

private:
    struct NFileItem
    {
        qsizetype entry = 0;
        NPackedFile file;
    };
    struct NStream
    {
        NOpenStream open;
        std::vector<NFileItem> files;
    };

    std::vector<NStream> streams;
    quint64 maxMemory = 0;
    std::optional<NArchiveError> listError;
};

}
