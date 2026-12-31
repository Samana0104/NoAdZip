#pragma once

#include "NFileReader.h"
#include "NPackedReader.h"

namespace NoAdZip
{

// What the readers of documents have in common
class NDocumentFiles final
{
public:
    static constexpr quint64 MAX_SIZE = 512ULL * 1024 * 1024; // of a stream that is read into memory

    NDocumentFiles() = delete;

    // Reads a whole stream. Throws TOO_LARGE above MAX_SIZE.
    [[nodiscard]] static QByteArray Read(const NFileReader& stream);
    // Data in memory as a file. container: where it came from
    [[nodiscard]] static NFileReaderPtr Wrap(const NFileReaderPtr& container, const QByteArray& data);
    // Adds a text file with the line ends and the mark that Windows programs expect. Does nothing for an empty text.
    static void AddText(NPackedReader& reader, const QString& path, QString text);
    // A code page of Windows, or 0 if it is not known. Bytes that are not valid do not stop this.
    [[nodiscard]] static QString DecodePage(const QByteArray& bytes, unsigned codePage);
    // The code page of a Windows language number
    [[nodiscard]] static unsigned GetPage(quint16 language);
    // One cell of a CSV file
    [[nodiscard]] static QByteArray QuoteCell(const QByteArray& text);
};

}
