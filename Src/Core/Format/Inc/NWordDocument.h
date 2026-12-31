#pragma once

#include "NCompoundParser.h"
#include "NOfficeCipher.h"

namespace NoAdZip
{

// Documents of Word 6 to 2003 (.doc)
class NWordDocument final
{
public:
    // source: the folder with the streams of the document. Throws ENCRYPTED or WRONG_PASSWORD.
    NWordDocument(const NCompoundStreams& streams, const QString& source);

    // Adds the texts and the pictures.
    void AddFiles(NPackedReader& reader, const QString& folder) const;

private:
    // How one piece of the text is stored
    struct NPiece
    {
        quint64 offset = 0;
        quint32 count = 0; // of letters
        bool isWide = false;
    };

    void ReadHeader();
    void ReadPieces(const QByteArray& list);
    [[nodiscard]] QString ReadText() const;

    NFileReaderPtr document;
    NFileReaderPtr table;
    NFileReaderPtr pictures; // can be nullptr
    bool isOld = false;      // before Word 97
    unsigned codePage = 0;
    std::vector<quint32> partSizes; // in letters: the text itself, footnotes, and so on
    std::vector<NPiece> pieces;
};

}
