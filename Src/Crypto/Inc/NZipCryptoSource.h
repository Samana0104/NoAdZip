#pragma once

#include <QByteArray>

#include "NByteSource.h"

namespace NoAdZip
{

// The old encryption of zip, which ALZ and EGG use too. It is weak, but very common.
class NZipCryptoSource final : public NByteSource
{
public:
    static constexpr size_t HEADER_SIZE = 12;

    // header: the random bytes in front of the data. Throws WRONG_PASSWORD if its last byte is not checkByte.
    // One in 256 wrong passwords is not noticed here.
    NZipCryptoSource(NSourcePtr source, const QByteArray& password, const QByteArray& header, quint8 checkByte);

    [[nodiscard]] size_t Read(quint8* out, size_t size) override;

private:
    void UpdateKeys(quint8 plain);
    [[nodiscard]] quint8 Decrypt(quint8 value);

    NSourcePtr source;
    std::array<quint32, 3> keys;
};

}
