#pragma once

#include <QByteArray>
#include <QMessageAuthenticationCode>

#include "NByteSource.h"

namespace NoAdZip
{

// The encryption of WinZip, which EGG uses too: a salt, two bytes to check the password, the data, and a checksum with a key.
class NSaltedSource final : public NByteSource
{
public:
    static constexpr qsizetype CHECK_SIZE = 2;
    static constexpr qsizetype MAC_SIZE = 10;
    static constexpr int ROUNDS = 1000; // to make the key

    enum class NCipherKind
    {
        AES,
        LEA
    };
    struct NSettings
    {
        NCipherKind kind = NCipherKind::AES;
        qsizetype keySize = 0; // in bytes
        QByteArray salt;       // half as long as the key
        QByteArray check;
        QByteArray mac; // of the encrypted data
    };

    // size: of the encrypted data. Throws WRONG_PASSWORD.
    NSaltedSource(NSourcePtr source, quint64 size, const QByteArray& password, const NSettings& settings);

    [[nodiscard]] size_t Read(quint8* out, size_t size) override;

private:
    class NMacSource;

    NSourcePtr source;
};

}
