#pragma once

#include "NFileReader.h"
#include "NPackedReader.h"

namespace NoAdZip
{

// A file of an old Mac has two parts: its data, and a list of resources such as icons. This has what formats for them share.
struct NMacFile
{
    QByteArray name;
    QByteArray kind = QByteArray(8, '\0'); // the type and the program, 4 letters each
    quint16 flags = 0;
    quint32 created = 0;
    quint32 modified = 0; // seconds since 1904

    // BinHex: the line before the text, and the letters for 6 bits
    static constexpr QByteArrayView TEXT_MARK{ "(This file must be converted with BinHex" };
    static constexpr QByteArrayView TEXT_LETTERS{ "!\"#$%&'()*+,-012345689@ABCDEFGHIJKLMNPQRSTUVXYZ[`abcdefhijklmpqr" };

    // The path of the file that holds the resources and the kind on other systems. Macs join both again.
    [[nodiscard]] static QString GetResourcePath(const QString& path);
    // Looks at the start.
    [[nodiscard]] static bool IsResourceFile(NByteSource& source);
    // Reads such a file. Returns nothing if it is another one. resource: where the resources are in it
    [[nodiscard]] static std::optional<NMacFile> ReadResourceFile(const QByteArray& data, NExtent& resource);
    // The start of such a file, before the resources
    [[nodiscard]] QByteArray MakeResourceHead(quint32 resourceSize) const;

    [[nodiscard]] static QString DecodeName(const QByteArray& name);
    // At most maxSize bytes. Letters that old Macs do not have become '_'.
    [[nodiscard]] static QByteArray EncodeName(const QString& name, qsizetype maxSize);
    [[nodiscard]] static QDateTime DecodeTime(quint32 time);
    [[nodiscard]] static quint32 EncodeTime(const QDateTime& time);
    [[nodiscard]] static quint16 GetCrc(quint16 crc, std::span<const quint8> data);

    // Adds the file, and the one with its resources if there are any.
    void AddTo(NPackedReader& reader, const QString& path, quint64 dataSize, NPackedReader::NOpenStream openData, quint32 resourceSize, NPackedReader::NOpenStream openResource, bool isEncrypted = false) const;
};

}
