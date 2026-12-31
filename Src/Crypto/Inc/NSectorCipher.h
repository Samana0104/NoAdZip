#pragma once

#include "NAes.h"

namespace NoAdZip
{

// Decrypts sectors of a disk, each on its own (AES-XTS).
class NSectorCipher final
{
public:
    static constexpr size_t SECTOR_SIZE = 512;

    // key: for the data. numberKey: for the number of the sector
    NSectorCipher(const QByteArray& key, const QByteArray& numberKey);

    // size: whole sectors
    void Decrypt(quint8* data, size_t size, quint64 firstSector) const;

private:
    static constexpr size_t BLOCKS = SECTOR_SIZE / NBlockCipher::BLOCK_SIZE;

    NAes aes;
    NAes numberAes;
};

}
