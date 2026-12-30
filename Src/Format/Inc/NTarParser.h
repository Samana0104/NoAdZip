#pragma once

#include <QHash>

#include "NContainer.h"
#include "NInputBuffer.h"

namespace NoAdZip
{

// Reads the headers of a tar archive: the old format, ustar, pax, and GNU tar, with sparse files.
class NTarParser final
{
public:
    static constexpr size_t BLOCK_SIZE = 512;

    explicit NTarParser(const NContainer& container);

    // Checks the first block of the data.
    [[nodiscard]] static bool IsMatch(const QByteArray& head);
    [[nodiscard]] NArchiveReaderPtr Parse();

private:
    struct NHeader
    {
        char type = '0';
        QByteArray name;
        QByteArray linkName;
        quint64 size = 0;
        qint64 modified = 0;
        quint32 mode = 0;
        QByteArray block;
    };

    [[nodiscard]] static bool HasValidChecksum(const QByteArray& block);
    // Returns false at the end of the archive.
    [[nodiscard]] bool ReadHeader(NHeader& header);
    void ReadEntries();
    void ReadEntry(NHeader& header);
    void ReadPaxRecords(quint64 size);
    // Reads data that belongs to the next header, such as a long name.
    [[nodiscard]] QByteArray ReadText(quint64 size);
    void ReadGnuPieces(const NHeader& header, quint64& fileSize);
    void ReadPaxPieces(quint64& packedSize, quint64& fileSize);
    void AddPiece(quint64 offset, quint64 size);
    void CheckPieces(quint64 packedSize, quint64 fileSize) const;
    void SkipToBlock();

    const NContainer& container;
    std::unique_ptr<NPackedReader> reader;
    std::unique_ptr<NInputBuffer> input;
    QHash<QByteArray, QByteArray> records; // for the next entry only
    bool isPax = false;
    QByteArray longName;
    QByteArray longLinkName;
    std::vector<NSparsePiece> pieces;
};

}
