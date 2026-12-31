#pragma once

#include <QByteArray>

namespace NoAdZip
{

// The old encryption of zip, which ALZ and EGG use too. It is weak, but very common.
class NZipCryptoKeys final
{
public:
    explicit NZipCryptoKeys(const QByteArray& password);

    // All data of a file has to go through in order.
    void Decrypt(quint8* data, size_t size);
    void Encrypt(quint8* data, size_t size);

private:
    void Update(quint8 plain);
    [[nodiscard]] quint8 GetMask() const;

    std::array<quint32, 3> keys;
};

}
