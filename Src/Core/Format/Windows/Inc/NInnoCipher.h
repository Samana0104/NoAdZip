#pragma once

#include "NByteSource.h"
#include "NFileReader.h"
#include "NInnoScript.h"

namespace NoAdZip
{

// The encryption of Inno Setup. The key is made when it is first needed, because that is slow.
class NInnoCipher final
{
public:
    // The parts of the script have numbers of their own, which no slice has.
    static constexpr quint32 FILE_BLOCK = 0xFFFFFFFE;
    static constexpr quint32 LOCATION_BLOCK = 0xFFFFFFFD;

    NInnoCipher(NFileReaderPtr file, NInnoScript::NPasswordCheck check, quint32 version, bool isUnicode);

    // start, slice: where the data is. Throws ENCRYPTED or WRONG_PASSWORD.
    [[nodiscard]] NSourcePtr Open(NSourcePtr source, quint64 start, quint32 slice);

private:
    [[nodiscard]] QByteArray GetKey();
    [[nodiscard]] QByteArray FindOldPassword(const QString& password) const;
    [[nodiscard]] QByteArray MakeNewKey(const QString& password) const;
    [[nodiscard]] QByteArray MakeNonce(quint64 start, quint32 slice) const;

    NFileReaderPtr file;
    NInnoScript::NPasswordCheck check;
    bool isUnicode;
    bool isSha1; // or MD5
    std::mutex mutex;
    QByteArray key; // of the new encryption, or the password in the old one
    bool hasKey = false;
};

using NInnoCipherPtr = std::shared_ptr<NInnoCipher>;

}
