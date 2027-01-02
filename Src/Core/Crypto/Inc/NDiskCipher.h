#pragma once

#include "NFileReader.h"
#include "NSectorCipher.h"

namespace NoAdZip
{

// Decrypts the sectors of a disk with AES. What is mixed with the first block of a sector depends on its place.
class NDiskCipher final
{
public:
    enum class NMode
    {
        XTS,          // The key has two halves.
        CHAIN_NUMBER, // CBC that starts with the number of the sector
        CHAIN_HASHED, // the number, encrypted with the hash of the key (ESSIV)
        CHAIN_PLACE,  // the place in bytes, encrypted with the key
        DIFFUSER      // the same, and then the bytes of the sector are mixed. The second half of the key is for that.
    };

    // unit: what a sector number counts
    NDiskCipher(NMode mode, const QByteArray& key, size_t sectorSize, size_t unit = NSectorCipher::SECTOR_SIZE);

    // data: whole sectors. place: of the first byte on the disk
    void Decrypt(std::span<quint8> data, quint64 place) const;

    // Shows a part of a file in its plain form. place: of the first byte, as the sector numbers count it
    [[nodiscard]] static NFileReaderPtr Open(const std::shared_ptr<const NDiskCipher>& cipher, const NFileReaderPtr& file, const NExtent& part, quint64 place = 0);

private:
    void DecryptSector(std::span<quint8> sector, quint64 place) const;

    NMode mode;
    size_t sectorSize;
    size_t unit;
    std::unique_ptr<const NSectorCipher> sectors; // for XTS
    std::unique_ptr<const NAes> aes;              // for the others
    std::unique_ptr<const NAes> startAes;
};

}
