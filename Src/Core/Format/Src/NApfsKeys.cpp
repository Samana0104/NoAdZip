#include "NApfsKeys.h"

#include <QtEndian>

#include "NAes.h"
#include "NArchiveError.h"
#include "NByteParser.h"
#include "NKeyMaker.h"

namespace NoAdZip
{

namespace
{

constexpr qsizetype KEY_SIZE = 32;
constexpr qsizetype HALF_KEY_SIZE = KEY_SIZE / 2;
constexpr qsizetype WRAP_SIZE = 8; // a wrapped key is longer by this

// The fields of a key, by their tags (DER)
using NFields = QHash<quint8, QByteArray>;

NFields ReadFields(const QByteArray& data)
{
    constexpr quint8 LONG_LENGTH = 0x80;
    constexpr quint8 TAG_MASK = 0x1F;
    NFields fields;
    NByteParser parser(data);
    while(parser.GetLeft() > 0)
    {
        const quint8 tag = parser.ReadU8();
        quint64 size = parser.ReadU8();
        if((size & LONG_LENGTH) != 0)
        {
            const quint64 byteCount = size & ~quint64{ LONG_LENGTH };
            if(byteCount > sizeof(quint32))
            {
                ThrowDamaged();
            }
            size = 0;
            for(quint64 index = 0; index < byteCount; index++)
            {
                size = size << 8 | parser.ReadU8();
            }
        }
        fields.insert(tag & TAG_MASK, parser.ReadBytes(size));
    }
    return fields;
}

quint64 ReadNumber(const QByteArray& bytes)
{
    quint64 value = 0;
    for(const char byte : bytes)
    {
        value = value << 8 | static_cast<quint8>(byte);
    }
    return value;
}

// The part of a key that has the wrapped key itself. The rest is a checksum around it.
NFields ReadKey(const QByteArray& data)
{
    constexpr quint8 TAG_SEQUENCE = 0x10;
    constexpr quint8 TAG_KEY = 3;
    const NFields fields = ReadFields(ReadFields(data).value(TAG_SEQUENCE));
    const NFields key = ReadFields(fields.value(TAG_KEY));
    return key;
}

// The standard way to wrap keys (RFC 3394). Empty if the key is wrong.
QByteArray Unwrap(const QByteArray& wrapped, const QByteArray& key)
{
    constexpr int ROUNDS = 6;
    constexpr quint64 MARK = 0xA6A6A6A6A6A6A6A6;
    const qsizetype count = wrapped.size() / WRAP_SIZE - 1;
    if(count < 2 || wrapped.size() % WRAP_SIZE != 0)
    {
        ThrowDamaged();
    }
    const NAes aes(key);
    quint64 first = qFromBigEndian<quint64>(wrapped.constData());
    QByteArray result = wrapped.sliced(WRAP_SIZE);
    for(int round = ROUNDS - 1; round >= 0; round--)
    {
        for(qsizetype index = count; index > 0; index--)
        {
            char* const part = result.data() + (index - 1) * WRAP_SIZE;
            std::array<NBlockCipher::NBlock, 1> block;
            qToBigEndian<quint64>(first ^ static_cast<quint64>(count * round + index), block[0].data());
            std::memcpy(block[0].data() + WRAP_SIZE, part, WRAP_SIZE);
            NBlockCipher::NBlock previous{};
            aes.DecryptChain(block, previous);
            first = qFromBigEndian<quint64>(block[0].data());
            std::memcpy(part, block[0].data() + WRAP_SIZE, WRAP_SIZE);
        }
    }
    if(first != MARK)
    {
        result.clear();
    }
    return result;
}

// Older volumes have a short key.
bool HasShortKey(const NFields& key)
{
    constexpr quint8 TAG_FLAGS = 2;
    constexpr qsizetype KIND_POS = 1;
    constexpr char SHORT_KEY = 2;
    const QByteArray flags = key.value(TAG_FLAGS);
    const bool isShort = flags.size() > KIND_POS && flags.at(KIND_POS) == 0 && flags.at(0) == SHORT_KEY;
    return isShort;
}

}

NApfsKeys::NApfsKeys(NFileReaderPtr file, const QByteArray& containerUuid, const NExtent& keyBag)
    : file(std::move(file))
    , containerUuid(containerUuid)
    , keyBag(keyBag)
{
}

std::vector<NApfsKeys::NItem> NApfsKeys::ReadBag(const QByteArray& uuid, const NExtent& place) const
{
    constexpr quint64 MAX_SIZE = 16 * 1024 * 1024;
    constexpr quint64 HEADER_SIZE = 32;
    constexpr quint64 ITEM_ALIGNMENT = 16;
    if(place.size == 0 || place.size > MAX_SIZE || place.size % NSectorCipher::SECTOR_SIZE != 0)
    {
        ThrowDamaged();
    }
    // The list is encrypted with the number that everyone can read, so that deleting it makes the volume unreadable.
    QByteArray data = this->file->ReadBlock(place.offset, place.size);
    NSectorCipher(uuid, uuid).Decrypt(reinterpret_cast<quint8*>(data.data()), static_cast<size_t>(data.size()), place.offset / NSectorCipher::SECTOR_SIZE);
    NByteParser parser(data);
    parser.Seek(HEADER_SIZE);
    parser.Skip(sizeof(quint16));
    const quint16 count = parser.ReadLe16();
    parser.Skip(sizeof(quint32) + 8);
    std::vector<NItem> items;
    for(quint16 index = 0; index < count; index++)
    {
        NItem item;
        item.uuid = parser.ReadBytes(UUID_SIZE);
        item.kind = parser.ReadLe16();
        const quint16 size = parser.ReadLe16();
        parser.Skip(sizeof(quint32));
        item.data = parser.ReadBytes(size);
        parser.Seek((parser.GetPos() + ITEM_ALIGNMENT - 1) / ITEM_ALIGNMENT * ITEM_ALIGNMENT);
        items.push_back(std::move(item));
    }
    return items;
}

std::shared_ptr<const NSectorCipher> NApfsKeys::Unlock(const QByteArray& volumeUuid, quint64 blockSize) const
{
    constexpr quint16 KIND_VOLUME_KEY = 2;
    constexpr quint16 KIND_USER_KEYS = 3; // in the first list, where the list of the volume is. There, a key of a user
    constexpr quint8 TAG_WRAPPED = 3;
    constexpr quint8 TAG_ROUNDS = 4;
    constexpr quint8 TAG_SALT = 5;
    constexpr quint8 TAG_UUID = 1;
    constexpr quint64 MAX_ROUNDS = 100 * 1000 * 1000;
    QByteArray volumeKeyData;
    NExtent userBag;
    for(const NItem& item : ReadBag(this->containerUuid, this->keyBag))
    {
        if(item.uuid != volumeUuid)
        {
            continue;
        }
        if(item.kind == KIND_VOLUME_KEY)
        {
            volumeKeyData = item.data;
        }
        else if(item.kind == KIND_USER_KEYS)
        {
            NByteParser place(item.data);
            const quint64 block = place.ReadLe64();
            const quint64 count = place.ReadLe64();
            if(block > this->file->GetSize() / blockSize || count > this->file->GetSize() / blockSize)
            {
                ThrowDamaged();
            }
            userBag = { block * blockSize, count * blockSize };
        }
    }
    if(volumeKeyData.isEmpty() || userBag.size == 0)
    {
        ThrowUnsupported(QStringLiteral("APFS encryption"));
    }

    const QByteArray password = this->file->GetPassword().toUtf8();
    const NFields volumeKey = ReadKey(volumeKeyData);
    for(const NItem& item : ReadBag(volumeUuid, userBag))
    {
        if(item.kind != KIND_USER_KEYS)
        {
            continue;
        }
        // The password opens the key of the user, which opens the key of the volume.
        const NFields userKey = ReadKey(item.data);
        const quint64 rounds = ReadNumber(userKey.value(TAG_ROUNDS));
        if(rounds == 0 || rounds > MAX_ROUNDS)
        {
            continue; // not made from a password
        }
        const qsizetype userKeySize = HasShortKey(userKey) ? HALF_KEY_SIZE : KEY_SIZE;
        const QByteArray passwordKey = NKeyMaker::MakePbkdf2(QCryptographicHash::Sha256, password, userKey.value(TAG_SALT), static_cast<int>(rounds), userKeySize);
        const QByteArray opened = Unwrap(userKey.value(TAG_WRAPPED).first(std::min(userKeySize + WRAP_SIZE, userKey.value(TAG_WRAPPED).size())), passwordKey);
        if(opened.isEmpty())
        {
            continue;
        }
        const bool isShort = HasShortKey(volumeKey);
        const QByteArray wrapped = volumeKey.value(TAG_WRAPPED);
        const QByteArray key = Unwrap(isShort ? wrapped.first(std::min(HALF_KEY_SIZE + WRAP_SIZE, wrapped.size())) : wrapped, opened);
        if(key.size() < (isShort ? HALF_KEY_SIZE : KEY_SIZE))
        {
            ThrowDamaged();
        }
        const QByteArray numberKey = isShort ? QCryptographicHash::hash(key + volumeKey.value(TAG_UUID), QCryptographicHash::Sha256) : key.sliced(HALF_KEY_SIZE);
        const auto cipher = std::make_shared<const NSectorCipher>(key.first(HALF_KEY_SIZE), numberKey.first(HALF_KEY_SIZE));
        return cipher;
    }
    throw NArchiveError(NArchiveErrorKind::WRONG_PASSWORD);
}

}
