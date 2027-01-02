#include "NDmgCipher.h"

#include <QMessageAuthenticationCode>
#include <QtEndian>

#include "NAes.h"
#include "NArchiveError.h"
#include "NByteParser.h"
#include "NKeyMaker.h"
#include "NTripleDes.h"

namespace NoAdZip
{

namespace
{

constexpr size_t AES_BLOCK = NBlockCipher::BLOCK_SIZE;
constexpr qsizetype MAC_KEY_SIZE = 20;

struct NKeys
{
    QByteArray key;
    QByteArray macKey; // makes the start block of each chunk from its number
};

// Returns nullopt if the password does not fit.
std::optional<NKeys> ReadKeys(const NFileReader& file, quint64 pos, qsizetype keySize, const QByteArray& password)
{
    constexpr quint32 KDF_PBKDF2 = 103;
    constexpr quint32 CIPHER_TRIPLE_DES = 17;
    constexpr quint64 HEADER_SIZE = 104;
    constexpr quint32 MAX_ROUNDS = 10 * 1000 * 1000;
    constexpr quint32 MAX_SALT = 32;
    constexpr quint32 MAX_PACKED = 512;
    NByteParser header(file.ReadBlock(pos, HEADER_SIZE));
    const quint32 kdf = header.ReadBe32();
    header.Skip(sizeof(quint32)); // the hash, always SHA-1
    const quint32 rounds = header.ReadBe32();
    const quint32 saltSize = header.ReadBe32();
    const QByteArray salt = header.ReadBytes(MAX_SALT);
    header.Skip(sizeof(quint32));
    const QByteArray startBlock = header.ReadBytes(MAX_SALT);
    const quint32 cipherBits = header.ReadBe32();
    const quint32 cipher = header.ReadBe32();
    header.Skip(2 * sizeof(quint32)); // padding and mode
    const quint32 packedSize = header.ReadBe32();
    if(kdf != KDF_PBKDF2 || cipher != CIPHER_TRIPLE_DES || cipherBits != NTripleDes::KEY_SIZE * 8)
    {
        ThrowUnsupported(QStringLiteral("DMG key %1/%2").arg(kdf).arg(cipher));
    }
    if(rounds == 0 || rounds > MAX_ROUNDS || saltSize > MAX_SALT || packedSize == 0 || packedSize > MAX_PACKED || packedSize % NTripleDes::BLOCK_SIZE != 0)
    {
        ThrowDamaged();
    }

    const QByteArray packed = file.ReadBlock(pos + HEADER_SIZE, packedSize);
    const QByteArray passwordKey = NKeyMaker::MakePbkdf2(QCryptographicHash::Sha1, password, salt.first(saltSize), static_cast<int>(rounds), NTripleDes::KEY_SIZE);
    const QByteArray plain = NTripleDes(passwordKey).DecryptChain(packed, startBlock);
    // Both keys, a mark, and padding whose bytes say how long it is
    const QByteArray mark("CKIE\0", 5);
    const qsizetype padding = plain.back();
    std::optional<NKeys> keys;
    if(padding > 0 && padding <= static_cast<qsizetype>(NTripleDes::BLOCK_SIZE) && plain.endsWith(mark + QByteArray(padding, static_cast<char>(padding))) &&
       plain.size() - padding - mark.size() >= keySize + MAC_KEY_SIZE)
    {
        keys = { plain.first(keySize), plain.sliced(keySize, MAC_KEY_SIZE) };
    }
    return keys;
}

// The data is cut into chunks that are encrypted on their own, so any place can be read.
class NChunkReader final
{
public:
    NChunkReader(NFileReaderPtr file, const NKeys& keys, quint64 start, quint64 size, quint64 chunkSize)
        : file(std::move(file))
        , aes(keys.key)
        , macKey(keys.macKey)
        , start(start)
        , size(size)
        , chunkSize(chunkSize)
    {
    }

    [[nodiscard]] size_t ReadAt(quint64 offset, quint8* out, size_t wanted) const
    {
        constexpr quint64 CHUNKS_AT_ONCE = 256;
        const size_t total = static_cast<size_t>(std::min<quint64>(wanted, this->size - std::min(offset, this->size)));
        size_t done = 0;
        std::vector<NBlockCipher::NBlock> blocks;
        while(done < total)
        {
            const quint64 first = (offset + done) / this->chunkSize;
            const quint64 skipped = (offset + done) % this->chunkSize;
            const quint64 count = std::min(CHUNKS_AT_ONCE, (skipped + total - done + this->chunkSize - 1) / this->chunkSize);
            // The last chunk is stored in whole.
            blocks.resize(static_cast<size_t>(count * this->chunkSize) / AES_BLOCK);
            quint8* const bytes = blocks.front().data();
            const size_t byteCount = blocks.size() * AES_BLOCK;
            const size_t readSize = this->file->ReadAt(this->start + first * this->chunkSize, bytes, byteCount);
            if(readSize < std::min<quint64>(byteCount, skipped + total - done))
            {
                ThrowDamaged();
            }
            for(quint64 chunk = 0; chunk < count; chunk++)
            {
                const size_t blockCount = static_cast<size_t>(this->chunkSize) / AES_BLOCK;
                NBlockCipher::NBlock previous = GetStartBlock(static_cast<quint32>(first + chunk));
                this->aes.DecryptChain(std::span(blocks).subspan(static_cast<size_t>(chunk) * blockCount, blockCount), previous);
            }
            const size_t copied = std::min(total - done, byteCount - static_cast<size_t>(skipped));
            std::memcpy(out + done, bytes + skipped, copied);
            done += copied;
        }
        return total;
    }

private:
    [[nodiscard]] NBlockCipher::NBlock GetStartBlock(quint32 chunk) const
    {
        std::array<char, sizeof(quint32)> number;
        qToBigEndian(chunk, number.data());
        const QByteArray mac = QMessageAuthenticationCode::hash(QByteArray(number.data(), number.size()), this->macKey, QCryptographicHash::Sha1);
        NBlockCipher::NBlock block;
        std::memcpy(block.data(), mac.constData(), block.size());
        return block;
    }

    NFileReaderPtr file;
    NAes aes;
    QByteArray macKey;
    quint64 start;
    quint64 size;
    quint64 chunkSize;
};

}

bool NDmgCipher::IsMatch(const NFileReader& file)
{
    const bool isMatch = file.Peek(0, 8) == "encrcdsa";
    return isMatch;
}

NFileReaderPtr NDmgCipher::Open(const NFileReaderPtr& file)
{
    constexpr quint64 HEADER_SIZE = 76;
    constexpr quint32 VERSION = 2;
    constexpr quint32 CIPHER_AES = 0x80000001;
    constexpr quint32 KEY_PASSWORD = 1;
    constexpr quint32 MAX_KEYS = 64;
    constexpr quint32 MAX_CHUNK = 1024 * 1024;
    constexpr quint64 KEY_ITEM_SIZE = 20;
    NByteParser header(file->ReadBlock(0, HEADER_SIZE));
    header.Seek(8);
    const quint32 version = header.ReadBe32();
    header.Skip(2 * sizeof(quint32)); // the size of the start block, and the mode
    const quint32 cipher = header.ReadBe32();
    const quint32 keyBits = header.ReadBe32();
    if(version != VERSION || cipher != CIPHER_AES || (keyBits != 128 && keyBits != 256))
    {
        ThrowUnsupported(QStringLiteral("DMG encryption %1/%2").arg(version).arg(keyBits));
    }
    header.Seek(52);
    const quint32 chunkSize = header.ReadBe32();
    const quint64 size = header.ReadBe64();
    const quint64 start = header.ReadBe64();
    const quint32 keyCount = header.ReadBe32();
    if(chunkSize == 0 || chunkSize > MAX_CHUNK || chunkSize % AES_BLOCK != 0 || start > file->GetSize() || size > file->GetSize() - start || keyCount > MAX_KEYS)
    {
        ThrowDamaged();
    }

    const QByteArray password = file->GetPassword().toUtf8();
    std::optional<NKeys> keys;
    bool hasPasswordKey = false;
    NByteParser list(file->ReadBlock(HEADER_SIZE, keyCount * KEY_ITEM_SIZE));
    for(quint32 index = 0; index < keyCount && !keys; index++)
    {
        const quint32 kind = list.ReadBe32();
        const quint64 pos = list.ReadBe64();
        list.Skip(sizeof(quint64));
        if(kind == KEY_PASSWORD)
        {
            hasPasswordKey = true;
            keys = ReadKeys(*file, pos, keyBits / 8, password);
        }
    }
    if(!hasPasswordKey)
    {
        ThrowUnsupported(QStringLiteral("DMG certificate"));
    }
    if(!keys)
    {
        throw NArchiveError(NArchiveErrorKind::WRONG_PASSWORD);
    }
    const auto chunks = std::make_shared<const NChunkReader>(file, *keys, start, size, chunkSize);
    const auto image = std::make_shared<NFileReader>(file, size, [chunks](quint64 offset, quint8* out, size_t wanted)
                                                     {
                                                         const size_t count = chunks->ReadAt(offset, out, wanted);
                                                         return count;
                                                     });
    return image;
}

}
