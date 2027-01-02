#pragma once

#include "NFileReader.h"

namespace NoAdZip
{

// Decrypts programs for the Nintendo 3DS with the keys of the user (NKeyRing).
// The console makes each key from two halves. The first one (KeyX) belongs to the console, and the second one (KeyY) comes from the file.
class N3dsCipher final
{
public:
    enum class NPart : quint8
    {
        EXTENDED_HEADER = 1,
        PROGRAMS = 2,
        FILES = 3
    };

    // header: the first 512 bytes of the program (NCCH)
    N3dsCipher(NFileReaderPtr file, const QByteArray& header);

    // Shows a part as plain data. isNewKey: newer games use another key for their files and their code
    [[nodiscard]] NFileReaderPtr Open(NPart part, const NExtent& data, bool isNewKey) const;
    // Throws WRONG_KEY if the plain data does not have this hash (SHA-256).
    static void CheckHash(const NFileReader& plain, quint64 size, const QByteArray& hash);

    // The contents of a download (CIA). ticket: behind its signature
    [[nodiscard]] static QByteArray GetTitleKey(const NFileReader& file, const QByteArray& ticket);
    [[nodiscard]] static NFileReaderPtr OpenContent(const NFileReaderPtr& file, const NExtent& data, const QByteArray& titleKey, quint16 number);

private:
    [[nodiscard]] static QByteArray GetKey(const NFileReader& file, const QString& name);
    [[nodiscard]] static QByteArray Mix(const NFileReader& file, const QByteArray& keyX, const QByteArray& keyY);

    NFileReaderPtr file;
    QByteArray oldKey;
    std::function<QByteArray()> makeNewKey; // Only games with files and code need it.
    QByteArray partitionId;
    quint16 version = 0;
};

}
