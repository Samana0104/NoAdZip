#include "NZpaqCipher.h"

#include <QCryptographicHash>
#include <QRandomGenerator>
#include <QtEndian>

#include "NScrypt.h"

namespace NoAdZip
{

NZpaqCipher::NZpaqCipher(const QString& password, const QByteArray& salt)
    : salt(salt)
    , aes(MakeKey(password, salt))
{
}

QByteArray NZpaqCipher::MakeKey(const QString& password, const QByteArray& salt)
{
    constexpr size_t ROUNDS = 16384;
    constexpr size_t BLOCK_COUNT = 8;
    constexpr qsizetype KEY_SIZE = 32;
    const QByteArray hash = QCryptographicHash::hash(password.toUtf8(), QCryptographicHash::Sha256);
    const QByteArray key = NScrypt::MakeKey(hash, salt, ROUNDS, BLOCK_COUNT, KEY_SIZE);
    return key;
}

QByteArray NZpaqCipher::MakeSalt()
{
    std::array<quint32, SALT_SIZE / sizeof(quint32)> words;
    QRandomGenerator::system()->fillRange(words.data(), static_cast<qsizetype>(words.size()));
    QByteArray made(reinterpret_cast<const char*>(words.data()), SALT_SIZE);
    if(made.startsWith('z') || made.startsWith('7')) // as archives without encryption do
    {
        made[0] = static_cast<char>(made.at(0) | 0x80);
    }
    return made;
}

// Mixes the data with encrypted block numbers (CTR).
void NZpaqCipher::Apply(quint8* data, size_t size, quint64 offset) const
{
    constexpr size_t BLOCKS_AT_ONCE = 256;
    constexpr size_t BLOCK_SIZE = NBlockCipher::BLOCK_SIZE;
    std::array<NBlockCipher::NBlock, BLOCKS_AT_ONCE> blocks;
    size_t done = 0;
    while(done < size)
    {
        const quint64 first = (offset + done) / BLOCK_SIZE;
        const size_t skipped = static_cast<size_t>((offset + done) % BLOCK_SIZE);
        for(size_t index = 0; index < blocks.size(); index++)
        {
            std::memcpy(blocks[index].data(), this->salt.constData(), sizeof(quint64));
            qToBigEndian<quint64>(first + index, blocks[index].data() + sizeof(quint64));
        }
        this->aes.Encrypt(blocks);
        const quint8* const mask = blocks.front().data() + skipped;
        const size_t count = std::min(size - done, sizeof(blocks) - skipped);
        for(size_t index = 0; index < count; index++)
        {
            data[done + index] ^= mask[index];
        }
        done += count;
    }
}

NFileReaderPtr NZpaqCipher::Open(const NFileReaderPtr& file)
{
    const auto cipher = std::make_shared<const NZpaqCipher>(file->GetPassword(), file->ReadBlock(0, SALT_SIZE));
    const auto view = std::make_shared<NFileReader>(file, file->GetSize() - SALT_SIZE, [file, cipher](quint64 offset, quint8* out, size_t size)
                                                    {
                                                        const size_t count = file->ReadAt(offset + SALT_SIZE, out, size);
                                                        cipher->Apply(out, count, offset + SALT_SIZE);
                                                        return count;
                                                    });
    return view;
}

}
