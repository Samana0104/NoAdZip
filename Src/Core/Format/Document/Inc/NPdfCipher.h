#pragma once

#include "NFileReader.h"
#include "NPdfValue.h"

namespace NoAdZip
{

// The encryption that is part of the PDF standard: RC4 or AES, with a password that is often empty
class NPdfCipher final
{
public:
    // settings: the map of the file, without links. fileId: the first part of its number
    // file: has the password, which is often not needed
    // Throws ENCRYPTED, WRONG_PASSWORD, or UNSUPPORTED for other kinds such as certificates.
    NPdfCipher(const NPdfValue& settings, const QByteArray& fileId, const NFileReader& file);

    [[nodiscard]] QByteArray DecryptText(const QByteArray& data, quint32 object, quint32 generation) const;
    // filter: the name of a filter that only this stream uses, or empty
    [[nodiscard]] QByteArray DecryptStream(const QByteArray& data, quint32 object, quint32 generation, const QByteArray& filter) const;
    [[nodiscard]] bool HasPlainMetadata() const;
    // The filter of attached files, or empty if they use the same as the other streams
    [[nodiscard]] QByteArray GetFileFilter() const;

private:
    enum class NMethod : quint8
    {
        NONE,
        RC4,
        AES,     // with a key for each object
        AES_LONG // with one key for everything
    };

    [[nodiscard]] static NMethod GetMethod(const NPdfValue& settings, const QByteArray& filter);
    [[nodiscard]] QByteArray Decrypt(const QByteArray& data, quint32 object, quint32 generation, NMethod method) const;

    NPdfValue settings;
    QByteArray key;
    NMethod textMethod = NMethod::RC4;
    NMethod streamMethod = NMethod::RC4;
    bool hasPlainMetadata = false;
};

}
