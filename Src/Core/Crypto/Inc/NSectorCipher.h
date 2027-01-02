#pragma once

#include "NAes.h"

namespace NoAdZip
{

// Encrypts and decrypts sectors of a disk, each on its own (AES-XTS).
class NSectorCipher final
{
public:
    static constexpr size_t SECTOR_SIZE = 512;

    // key: for the data. numberKey: for the number of the sector
    NSectorCipher(const QByteArray& key, const QByteArray& numberKey);

    // size: whole sectors
    void Decrypt(quint8* data, size_t size, quint64 firstSector) const;

    // One sector of any size that a disk can have
    void DecryptSector(std::span<quint8> sector, quint64 number) const;
    void EncryptSector(std::span<quint8> sector, quint64 number) const;

private:
    NAes aes;
    NAes numberAes;
};

}
