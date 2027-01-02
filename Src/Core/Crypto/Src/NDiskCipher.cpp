#include "NDiskCipher.h"

#include <QCryptographicHash>
#include <QtEndian>

#include "NArchiveError.h"

namespace NoAdZip
{

namespace
{

using NBlock = NBlockCipher::NBlock;

// Undoes how the words of a sector were mixed with each other. first, second: from which words, as steps to the right
void Unmix(std::vector<quint32>& words, int cycles, size_t first, size_t second, const std::array<int, 4>& turns)
{
    const size_t count = words.size();
    for(int cycle = 0; cycle < cycles; cycle++)
    {
        for(size_t index = 0; index < count; index++)
        {
            words[index] += words[(index + first) % count] ^ std::rotl(words[(index + second) % count], turns[index % turns.size()]);
        }
    }
}

// The diffuser that Microsoft called Elephant
void RemoveDiffuser(std::span<quint8> sector)
{
    constexpr int FIRST_CYCLES = 3;
    constexpr int SECOND_CYCLES = 5;
    std::vector<quint32> words(sector.size() / sizeof(quint32));
    qFromLittleEndian<quint32>(sector.data(), static_cast<qsizetype>(words.size()), words.data());
    Unmix(words, FIRST_CYCLES, 2, 5, { 0, 10, 0, 25 });
    Unmix(words, SECOND_CYCLES, words.size() - 2, words.size() - 5, { 9, 0, 13, 0 });
    qToLittleEndian<quint32>(words.data(), static_cast<qsizetype>(words.size()), sector.data());
}

}

NDiskCipher::NDiskCipher(const NMode mode, const QByteArray& key, const size_t sectorSize, const size_t unit)
    : mode(mode)
    , sectorSize(sectorSize)
    , unit(unit)
{
    constexpr qsizetype MIN_KEY = 16;
    constexpr qsizetype MAX_KEY = 32;
    constexpr size_t MAX_SECTOR = 65536;
    const auto isKey = [](const qsizetype size)
    {
        return size == MIN_KEY || size == MIN_KEY + sizeof(quint64) || size == MAX_KEY;
    };
    const qsizetype half = key.size() / 2;
    const bool hasHalves = mode == NMode::XTS || mode == NMode::DIFFUSER;
    if(!std::has_single_bit(sectorSize) || sectorSize < NSectorCipher::SECTOR_SIZE || sectorSize > MAX_SECTOR || unit == 0 || !isKey(hasHalves ? half : key.size()))
    {
        ThrowDamaged();
    }
    if(mode == NMode::XTS)
    {
        this->sectors = std::make_unique<const NSectorCipher>(key.first(half), key.sliced(half));
        return;
    }
    this->aes = std::make_unique<const NAes>(hasHalves ? key.first(half) : key);
    if(mode == NMode::DIFFUSER)
    {
        this->startAes = std::make_unique<const NAes>(key.sliced(half));
    }
    else if(mode == NMode::CHAIN_HASHED)
    {
        this->startAes = std::make_unique<const NAes>(QCryptographicHash::hash(key, QCryptographicHash::Sha256));
    }
}

void NDiskCipher::Decrypt(std::span<quint8> data, const quint64 place) const
{
    for(size_t pos = 0; pos + this->sectorSize <= data.size(); pos += this->sectorSize)
    {
        DecryptSector(data.subspan(pos, this->sectorSize), place + pos);
    }
}

void NDiskCipher::DecryptSector(const std::span<quint8> sector, const quint64 place) const
{
    if(this->mode == NMode::XTS)
    {
        this->sectors->DecryptSector(sector, place / this->unit);
        return;
    }
    const bool isPlace = this->mode == NMode::CHAIN_PLACE || this->mode == NMode::DIFFUSER;
    NBlock start{};
    qToLittleEndian<quint64>(isPlace ? place : place / this->unit, start.data());
    std::array<NBlock, 2> mask{ start, start };
    mask[1].back() = 0x80;
    if(this->mode != NMode::CHAIN_NUMBER)
    {
        const NAes& used = isPlace ? *this->aes : *this->startAes;
        used.Encrypt(std::span(&start, 1));
    }
    this->aes->DecryptChain({ reinterpret_cast<NBlock*>(sector.data()), sector.size() / NBlockCipher::BLOCK_SIZE }, start);
    if(this->mode == NMode::DIFFUSER)
    {
        RemoveDiffuser(sector);
        this->startAes->Encrypt(mask);
        const std::span<const quint8> bytes(mask.front().data(), sizeof(mask));
        for(size_t index = 0; index < sector.size(); index++)
        {
            sector[index] ^= bytes[index % bytes.size()];
        }
    }
}

NFileReaderPtr NDiskCipher::Open(const std::shared_ptr<const NDiskCipher>& cipher, const NFileReaderPtr& file, const NExtent& part, const quint64 place)
{
    constexpr size_t AT_ONCE = 64 * 1024;
    if(part.offset > file->GetSize() || part.size > file->GetSize() - part.offset)
    {
        ThrowDamaged();
    }
    const quint64 size = part.size / cipher->sectorSize * cipher->sectorSize;
    const auto read = [cipher, file, part, place, size](const quint64 offset, quint8* const out, const size_t wanted)
    {
        const quint64 first = offset / cipher->sectorSize * cipher->sectorSize;
        const size_t skipped = static_cast<size_t>(offset - first);
        const size_t count = static_cast<size_t>(std::min<quint64>({ wanted, size - std::min(size, offset), AT_ONCE }));
        if(count == 0)
        {
            return size_t{ 0 };
        }
        QByteArray sectors = file->ReadBlock(part.offset + first, (skipped + count + cipher->sectorSize - 1) / cipher->sectorSize * cipher->sectorSize);
        cipher->Decrypt({ reinterpret_cast<quint8*>(sectors.data()), static_cast<size_t>(sectors.size()) }, place + first);
        std::memcpy(out, sectors.constData() + skipped, count);
        return count;
    };
    NFileReaderPtr view = std::make_shared<NFileReader>(file, size, read);
    return view;
}

}
