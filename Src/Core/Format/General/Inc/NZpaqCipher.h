#pragma once

#include "NAes.h"
#include "NFileReader.h"

namespace NoAdZip
{

// The encryption around a whole ZPAQ archive. The file looks random, so only its name says what it is.
class NZpaqCipher final
{
public:
    static constexpr quint64 SALT_SIZE = 32; // at the start of the file

    NZpaqCipher(const QString& password, const QByteArray& salt);

    // Encrypts and decrypts, which is the same. offset: in the file, with the salt
    void Apply(quint8* data, size_t size, quint64 offset) const;
    [[nodiscard]] static QByteArray MakeSalt();

    // The archive inside, as a file. Uses the password of the file. It does not notice a wrong one.
    [[nodiscard]] static NFileReaderPtr Open(const NFileReaderPtr& file);

private:
    [[nodiscard]] static QByteArray MakeKey(const QString& password, const QByteArray& salt);

    QByteArray salt;
    NAes aes;
};

}
