#pragma once

#include <QByteArray>
#include <QMessageAuthenticationCode>

#include "NByteSink.h"
#include "NCounterStream.h"

namespace NoAdZip
{

// Encrypts with AES-256 in the way of WinZip. NSaltedSource reads this.
class NSaltedSink final : public NByteSink
{
public:
    static constexpr qsizetype KEY_SIZE = 32;
    static constexpr qsizetype SALT_SIZE = KEY_SIZE / 2;
    static constexpr quint64 ADDED_SIZE = SALT_SIZE + 2 + 10; // salt, password check, and checksum

    // Slow, because the key is made from the password here.
    NSaltedSink(NByteSink& sink, const QByteArray& password);

    using NByteSink::Write;
    void Write(const quint8* data, size_t size) override;
    // Writes the checksum.
    void Finish();

private:
    struct NKeys
    {
        QByteArray salt;
        QByteArray bytes; // for the cipher, for the checksum, and the password check
    };

    NSaltedSink(NByteSink& sink, const NKeys& keys);
    [[nodiscard]] static NKeys MakeKeys(const QByteArray& password);

    NByteSink& sink;
    NCounterStream stream;
    QMessageAuthenticationCode mac;
    std::vector<quint8> buffer;
};

}
