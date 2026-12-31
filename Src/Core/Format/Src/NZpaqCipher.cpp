#include "NZpaqCipher.h"

#include <QCryptographicHash>
#include <QtEndian>

#include "NAes.h"
#include "NArchiveError.h"
#include "NScrypt.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 SALT_SIZE = 32;
constexpr size_t BLOCK_SIZE = NBlockCipher::BLOCK_SIZE;

// Mixes the data with encrypted block numbers (CTR). offset: in the file, with the salt
void Decrypt(const NAes& aes, const QByteArray& salt, quint8* data, size_t size, quint64 offset)
{
    constexpr size_t BLOCKS_AT_ONCE = 256;
    std::array<NBlockCipher::NBlock, BLOCKS_AT_ONCE> blocks;
    size_t done = 0;
    while(done < size)
    {
        const quint64 first = (offset + done) / BLOCK_SIZE;
        const size_t skipped = static_cast<size_t>((offset + done) % BLOCK_SIZE);
        for(size_t index = 0; index < blocks.size(); index++)
        {
            std::memcpy(blocks[index].data(), salt.constData(), sizeof(quint64));
            qToBigEndian<quint64>(first + index, blocks[index].data() + sizeof(quint64));
        }
        aes.Encrypt(blocks);
        const quint8* const mask = blocks.front().data() + skipped;
        const size_t count = std::min(size - done, sizeof(blocks) - skipped);
        for(size_t index = 0; index < count; index++)
        {
            data[done + index] ^= mask[index];
        }
        done += count;
    }
}

}

NFileReaderPtr NZpaqCipher::Open(const NFileReaderPtr& file)
{
    constexpr size_t ROUNDS = 16384;
    constexpr size_t BLOCK_COUNT = 8;
    constexpr qsizetype KEY_SIZE = 32;
    const QByteArray salt = file->ReadBlock(0, SALT_SIZE);
    const QByteArray password = QCryptographicHash::hash(file->GetPassword().toUtf8(), QCryptographicHash::Sha256);
    const auto aes = std::make_shared<const NAes>(NScrypt::MakeKey(password, salt, ROUNDS, BLOCK_COUNT, KEY_SIZE));
    const auto view = std::make_shared<NFileReader>(file, file->GetSize() - SALT_SIZE, [file, aes, salt](quint64 offset, quint8* out, size_t size)
                                                    {
                                                        const size_t count = file->ReadAt(offset + SALT_SIZE, out, size);
                                                        Decrypt(*aes, salt, out, count, offset + SALT_SIZE);
                                                        return count;
                                                    });
    return view;
}

}
