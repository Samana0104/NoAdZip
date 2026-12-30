#pragma once

#include "N7zFolder.h"
#include "NByteParser.h"
#include "NPackedReader.h"

namespace NoAdZip
{

// Reads the headers of a 7z archive.
class N7zParser final
{
public:
    static constexpr quint64 START_HEADER_SIZE = 32;

    // offset: where the archive starts in the file
    N7zParser(NFileReaderPtr file, quint64 offset);

    // Checks the signature and the checksum of the header at the start.
    [[nodiscard]] static bool IsStart(const NFileReader& file, quint64 offset);
    [[nodiscard]] NArchiveReaderPtr Parse();

private:
    struct NStreamInfo
    {
        std::vector<N7zFolder> folders;
        std::vector<size_t> fileCounts;           // for each folder
        std::vector<quint64> fileSizes;           // for all folders
        std::vector<std::optional<quint32>> crcs; // like fileSizes
    };
    struct NFileInfo
    {
        QString path;
        bool hasData = true;
        bool isEmptyFile = false;
        bool isAnti = false;
        quint64 modified = 0;
        quint32 attributes = 0;
    };

    // 1 to 9 bytes. The first byte tells how many follow.
    [[nodiscard]] static quint64 ReadNumber(NByteParser& parser);
    // The same, for a number of things that need at least one bit each. Throws DAMAGED if they cannot fit.
    [[nodiscard]] static size_t ReadCount(NByteParser& parser);
    [[nodiscard]] static std::vector<bool> ReadBits(NByteParser& parser, size_t count);
    // Like ReadBits, but with a short form if all bits are set
    [[nodiscard]] static std::vector<bool> ReadOptionalBits(NByteParser& parser, size_t count);
    [[nodiscard]] static std::vector<std::optional<quint32>> ReadCrcs(NByteParser& parser, size_t count);

    [[nodiscard]] QByteArray ReadHeader();
    [[nodiscard]] QByteArray ReadPackedHeader(const N7zFolder& folder) const;
    [[nodiscard]] NStreamInfo ReadStreamInfo(NByteParser& parser) const;
    [[nodiscard]] std::vector<N7zPackedStream> ReadPackInfo(NByteParser& parser) const;
    static void ReadFolders(NByteParser& parser, std::vector<N7zPackedStream> streams, NStreamInfo& info);
    [[nodiscard]] static N7zFolder ReadFolder(NByteParser& parser);
    static void ReadSubStreams(NByteParser& parser, NStreamInfo& info);
    [[nodiscard]] static std::vector<NFileInfo> ReadFiles(NByteParser& parser);
    void AddFiles(const NStreamInfo& info, const std::vector<NFileInfo>& files, NPackedReader& reader) const;

    NFileReaderPtr file;
    NKeyMakerPtr keys = std::make_shared<NKeyMaker>();
    quint64 offset;
};

}
