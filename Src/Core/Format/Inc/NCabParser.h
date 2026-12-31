#pragma once

#include "NByteParser.h"
#include "NCabFolder.h"
#include "NPackedReader.h"

namespace NoAdZip
{

// Reads the headers of a cabinet and of the other cabinets in its set.
class NCabParser final
{
public:
    explicit NCabParser(NFileReaderPtr file, quint64 offset);

    [[nodiscard]] static bool IsStart(const NFileReader& file, quint64 offset);
    [[nodiscard]] NArchiveReaderPtr Parse();

private:
    struct NCabinet
    {
        quint64 offset = 0; // in the joined file
        quint64 filesOffset = 0;
        quint32 fileCount = 0;
        QString previousName;
        QString nextName;
        std::vector<NCabFolder> folders;
    };
    struct NCabFile
    {
        NArchiveEntry entry;
        size_t folder = 0;
        quint64 offset = 0; // in the unpacked folder
        quint64 size = 0;
    };

    [[nodiscard]] NCabinet ReadCabinet(quint64 offset) const;
    // Opens another cabinet in the same folder. Returns nullopt if it does not exist.
    [[nodiscard]] std::optional<NCabinet> OpenOther(const QString& name);
    void AddCabinet(NCabinet cabinet, bool isFirst);
    void ReadFiles(const NCabinet& cabinet, size_t firstFolder, bool isContinued);

    NFileReaderPtr file;
    quint64 offset;
    std::vector<NCabFolder> folders;
    std::vector<NCabFile> files;
};

}
