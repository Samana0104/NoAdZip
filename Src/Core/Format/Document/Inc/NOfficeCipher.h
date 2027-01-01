#pragma once

#include <QByteArray>
#include <QString>

#include "NFileReader.h"
#include "NRc4.h"

namespace NoAdZip
{

// Documents of Office with a password. The newer ones are a whole package in one stream, encrypted with AES.
class NOfficePackageCipher final
{
public:
    NOfficePackageCipher() = delete;

    // info: the stream with the parameters. file: gives the password. Returns the package, which is a zip file.
    // Throws ENCRYPTED or WRONG_PASSWORD.
    [[nodiscard]] static NFileReaderPtr Open(const NFileReader& info, const NFileReaderPtr& package);
};

// The older documents encrypt their records with RC4. The key changes with each block.
class NOfficeRecordCipher final
{
public:
    // header: the parameters in the document. Throws ENCRYPTED or WRONG_PASSWORD.
    NOfficeRecordCipher(const QByteArray& header, const NFileReader& file);

    [[nodiscard]] NRc4 MakeCipher(quint32 block) const;
    // Decrypts data that starts at the first block.
    void Decrypt(QByteArray& data, qsizetype blockSize) const;

private:
    // Returns false if the password is wrong.
    [[nodiscard]] bool SetPassword(const QString& password, const QByteArray& salt, const QByteArray& verifier, const QByteArray& verifierHash);

    bool isOldMethod = false; // MD5 and 40 bits
    qsizetype keySize = 0;    // in bytes
    QByteArray baseKey;
};

}
