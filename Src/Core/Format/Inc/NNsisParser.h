#pragma once

#include "NContainer.h"

namespace NoAdZip
{

// Reads the script of a setup program made with NSIS. The script tells which files it installs, and where.
class NNsisParser final
{
public:
    explicit NNsisParser(NFileReaderPtr file);

    // Where the installer data starts in the program
    [[nodiscard]] static std::optional<quint64> FindData(const NFileReader& file);
    [[nodiscard]] NArchiveReaderPtr Parse();

private:
    enum class NMethod
    {
        STORED,
        DEFLATE,
        BZIP2,
        LZMA,
        LZMA_X86 // with a byte that tells if the x86 filter is used
    };
    // How the text of the script marks variables
    enum class NTextKind
    {
        NSIS2,
        NSIS2_UNICODE,
        NSIS3
    };
    struct NItem
    {
        NArchiveEntry entry;
        quint64 offset = 0; // from the start of the data
    };

    void DetectMethod(quint64 start, quint32 headerSize);
    // Opens packed data. size: nullopt for the rest of the file
    [[nodiscard]] static NSourcePtr OpenPacked(const NFileReaderPtr& file, NMethod method, quint64 offset, quint64 size);
    void ReadScript(const QByteArray& header);
    [[nodiscard]] QString ReadText(quint32 position) const;
    [[nodiscard]] static QString GetVariable(quint32 number);
    [[nodiscard]] static QString GetFolder(quint32 number);
    [[nodiscard]] QString MakePath(const QString& name) const;
    [[nodiscard]] NArchiveReaderPtr ListSolid(const NContainer& container, NByteSource& source, quint64 position);
    [[nodiscard]] NArchiveReaderPtr ListFiles(quint64 dataStart);

    NFileReaderPtr file;
    NMethod method = NMethod::STORED;
    bool isSolid = false;
    QByteArray texts; // all strings of the script
    bool isUnicode = false;
    NTextKind textKind = NTextKind::NSIS3;
    QString folder; // where the script puts files at the moment
    std::vector<NItem> items;
};

}
