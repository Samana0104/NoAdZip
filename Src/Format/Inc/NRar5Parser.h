#pragma once

#include "NByteParser.h"
#include "NKeyMaker.h"
#include "NRarItem.h"

namespace NoAdZip
{

// Reads the headers of the archives of RAR 5 and later.
class NRar5Parser final
{
public:
    // offset: of the first header after the signature. Reads until the end of the volume.
    NRar5Parser(const NFileReader& file, quint64 offset, NKeyMaker& keys);

    [[nodiscard]] NRarVolume Parse();

private:
    // Returns false after the last header.
    [[nodiscard]] bool ReadHeader();
    // Reads the header at the offset, and decrypts it if necessary. Sets dataOffset to what follows.
    [[nodiscard]] QByteArray ReadHeaderData(quint64& dataOffset) const;
    // Returns the size of a header with its checksum and its size, from its first bytes.
    [[nodiscard]] static quint64 GetHeaderSize(const QByteArray& start);
    void ReadEncryptionHeader(NByteParser& parser);
    [[nodiscard]] static quint64 ReadNumber(NByteParser& parser);
    void ReadMainHeader(NByteParser& parser);
    [[nodiscard]] NRarItem ReadFileHeader(NByteParser& parser);
    static void ReadExtras(NRarItem& item, NByteParser parser);
    static void ReadExtra(NRarItem& item, quint64 type, NByteParser& parser);

    const NFileReader& file;
    quint64 offset;
    NKeyMaker& keys;
    QByteArray headerKey; // empty if the headers are not encrypted
    NRarVolume volume;
};

}
