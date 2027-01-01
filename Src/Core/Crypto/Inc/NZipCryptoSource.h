#pragma once

#include <QByteArray>

#include "NByteSource.h"
#include "NZipCryptoKeys.h"

namespace NoAdZip
{

// Decrypts with the old encryption of zip.
class NZipCryptoSource final : public NByteSource
{
public:
    static constexpr size_t HEADER_SIZE = 12;

    // header: the random bytes in front of the data. Throws WRONG_PASSWORD if its last byte is not checkByte.
    // One in 256 wrong passwords is not noticed here.
    NZipCryptoSource(NSourcePtr source, const QByteArray& password, const QByteArray& header, quint8 checkByte);

    [[nodiscard]] size_t Read(quint8* out, size_t size) override;

private:
    NSourcePtr source;
    NZipCryptoKeys keys;
};

}
