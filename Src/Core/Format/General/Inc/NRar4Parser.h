#pragma once

#include "NByteParser.h"
#include "NKeyMaker.h"
#include "NRarItem.h"

namespace NoAdZip
{

// Reads the headers of the archives of RAR 1.5 to 4.
class NRar4Parser final
{
public:
    // offset: of the first header after the signature. Reads until the end of the volume.
    NRar4Parser(const NFileReader& file, quint64 offset, NKeyMaker& keys);

    [[nodiscard]] NRarVolume Parse();

private:
    // Returns false after the last header.
    [[nodiscard]] bool ReadHeader();
    // Reads the header at the offset, and decrypts it if necessary. Sets dataOffset to what follows.
    [[nodiscard]] QByteArray ReadHeaderData(quint64& dataOffset) const;
    void ReadFileHeader(NByteParser& parser, quint16 flags, quint32 packedLow, quint64 dataOffset);
    [[nodiscard]] static QString DecodeName(const QByteArray& name, bool isUnicode);
    // Adds the parts of a second that do not fit into the time of MS-DOS.
    static void ReadExtraTime(NArchiveEntry& entry, NByteParser& parser);

    const NFileReader& file;
    quint64 offset;
    NKeyMaker& keys;
    bool isEncrypted = false; // the headers after the first one
    NRarVolume volume;
};

}
