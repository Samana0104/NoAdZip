#include "NPdfCipher.h"

#include <QCryptographicHash>
#include <QtEndian>

#include "NAes.h"
#include "NArchiveError.h"
#include "NFuzzMode.h"
#include "NRc4.h"

namespace NoAdZip
{

namespace
{

using NHash = QCryptographicHash;

constexpr qsizetype BLOCK_SIZE = NAes::BLOCK_SIZE;
constexpr qsizetype LONG_KEY_SIZE = 32;
constexpr int OLD_REVISION = 2;
constexpr int FILTER_REVISION = 4;
constexpr int SHA_REVISION = 5;
constexpr int LAST_REVISION = 6;
constexpr int OLD_ROUNDS = 50;
constexpr quint8 OLD_MASKS = 20;

// Fills up short passwords.
constexpr QByteArrayView PADDING{ "\x28\xBF\x4E\x5E\x4E\x75\x8A\x41\x64\x00\x4E\x56\xFF\xFA\x01\x08\x2E\x2E\x00\xB6\xD0\x68\x3E\x80\x2F\x0C\xA9\xFE\x64\x53\x69\x7A", 32 };

[[nodiscard]] QByteArray ApplyRc4(const QByteArray& key, QByteArray data)
{
    NRc4 cipher(key);
    cipher.Apply({ reinterpret_cast<quint8*>(data.data()), static_cast<size_t>(data.size()) });
    return data;
}

// The same key again and again, each time with other bits
[[nodiscard]] QByteArray ApplyMasks(const QByteArray& key, QByteArray data, const bool isBackward)
{
    for(quint8 round = 0; round < OLD_MASKS; round++)
    {
        const quint8 mask = isBackward ? static_cast<quint8>(OLD_MASKS - 1 - round) : round;
        QByteArray masked = key;
        for(char& byte : masked)
        {
            byte = static_cast<char>(byte ^ mask);
        }
        data = ApplyRc4(masked, std::move(data));
    }
    return data;
}

// AES as a chain of blocks. Bytes after the last whole block are dropped.
[[nodiscard]] QByteArray ApplyAes(const QByteArray& key, const QByteArray& start, const QByteArray& data, const bool isEncrypting)
{
    const NAes aes(key);
    NAes::NBlock previous{};
    std::copy_n(start.begin(), std::min(start.size(), BLOCK_SIZE), previous.begin());
    std::vector<NAes::NBlock> blocks(static_cast<size_t>(data.size() / BLOCK_SIZE));
    const qsizetype size = static_cast<qsizetype>(blocks.size()) * BLOCK_SIZE;
    std::memcpy(blocks.data(), data.constData(), static_cast<size_t>(size));
    if(isEncrypting)
    {
        aes.EncryptChain(blocks, previous);
    }
    else
    {
        aes.DecryptChain(blocks, previous);
    }
    return { reinterpret_cast<const char*>(blocks.data()), size };
}

[[nodiscard]] QByteArray Pad(const QByteArray& password)
{
    return (password + PADDING.toByteArray()).first(PADDING.size());
}

// The values of the map up to revision 4
struct NOldSettings
{
    int revision = 0;
    qsizetype keySize = 0;
    QByteArray owner;
    QByteArray user;
    quint32 rights = 0;
    bool hasPlainMetadata = false;
    QByteArray fileId;
};

// Returns an empty key for a wrong password.
[[nodiscard]] QByteArray MakeUserKey(const NOldSettings& settings, const QByteArray& password)
{
    constexpr qsizetype CHECK_SIZE = 16;
    QByteArray rights(sizeof(quint32), Qt::Uninitialized);
    qToLittleEndian(settings.rights, rights.data());
    QByteArray seed = Pad(password) + settings.owner + rights + settings.fileId;
    if(settings.revision >= FILTER_REVISION && settings.hasPlainMetadata)
    {
        seed += QByteArrayLiteral("\xFF\xFF\xFF\xFF");
    }
    QByteArray key = NHash::hash(seed, NHash::Md5).first(settings.keySize);
    for(int round = 0; settings.revision > OLD_REVISION && round < OLD_ROUNDS; round++)
    {
        key = NHash::hash(key, NHash::Md5).first(settings.keySize);
    }
    bool isRight = false;
    if(settings.revision == OLD_REVISION)
    {
        isRight = ApplyRc4(key, settings.user) == PADDING;
    }
    else
    {
        const QByteArray check = ApplyMasks(key, NHash::hash(PADDING.toByteArray() + settings.fileId, NHash::Md5), false);
        isRight = check.first(CHECK_SIZE) == settings.user.first(CHECK_SIZE);
    }
    return isRight || IS_FUZZING ? key : QByteArray();
}

// The password of the owner opens the other one.
[[nodiscard]] QByteArray MakeOwnerKey(const NOldSettings& settings, const QByteArray& password)
{
    QByteArray key = NHash::hash(Pad(password), NHash::Md5);
    for(int round = 0; settings.revision > OLD_REVISION && round < OLD_ROUNDS; round++)
    {
        key = NHash::hash(key, NHash::Md5);
    }
    key.truncate(settings.keySize);
    const QByteArray userPassword = settings.revision == OLD_REVISION ? ApplyRc4(key, settings.owner) : ApplyMasks(key, settings.owner, true);
    const QByteArray result = MakeUserKey(settings, userPassword);
    return result;
}

[[nodiscard]] QByteArray MakeOldKey(const NPdfValue& map, const int revision, const QByteArray& fileId, const QString& password)
{
    constexpr qint64 BYTE_BITS = 8;
    constexpr qint64 MIN_BITS = 40;
    constexpr qint64 MAX_BITS = 128;
    NOldSettings settings;
    settings.revision = revision;
    settings.owner = map.Get("O").GetBytes().left(PADDING.size());
    settings.user = map.Get("U").GetBytes().left(PADDING.size());
    settings.rights = static_cast<quint32>(map.Get("P").GetInteger());
    settings.hasPlainMetadata = map.Get("EncryptMetadata").GetKind() == NPdfKind::TRUTH && !map.Get("EncryptMetadata").IsTrue();
    settings.fileId = fileId;
    const qint64 bits = map.Get("V").GetInteger() == 1 ? MIN_BITS : map.Get("V").GetInteger() == FILTER_REVISION ? MAX_BITS
                                                                                                                 : map.Get("Length").GetInteger(MIN_BITS);
    settings.keySize = static_cast<qsizetype>((bits < MIN_BITS ? bits * BYTE_BITS : bits) / BYTE_BITS); // some programs write bytes
    if(settings.owner.size() != PADDING.size() || settings.user.size() != PADDING.size() || settings.keySize < MIN_BITS / BYTE_BITS || settings.keySize > MAX_BITS / BYTE_BITS)
    {
        ThrowDamaged();
    }
    QByteArray key;
    for(const QByteArray& bytes : { password.toLatin1(), password.toUtf8() })
    {
        key = key.isEmpty() ? MakeUserKey(settings, bytes) : key;
        key = key.isEmpty() ? MakeOwnerKey(settings, bytes) : key;
    }
    return key;
}

// The hash of revision 6, which is slow on purpose. userCheck: only for the password of the owner
[[nodiscard]] QByteArray HashPassword(const int revision, const QByteArray& password, const QByteArray& salt, const QByteArray& userCheck)
{
    constexpr int MIN_ROUNDS = 64;
    constexpr int REPEATS = 64;
    constexpr int KINDS = 3;
    QByteArray hash = NHash::hash(password + salt + userCheck, NHash::Sha256);
    int last = 0;
    for(int round = 0; revision == LAST_REVISION && (round < MIN_ROUNDS || last > round - LONG_KEY_SIZE); round++)
    {
        const QByteArray mixed = ApplyAes(hash.first(BLOCK_SIZE), hash.sliced(BLOCK_SIZE, BLOCK_SIZE), (password + hash + userCheck).repeated(REPEATS), true);
        int sum = 0;
        for(const char byte : mixed.first(BLOCK_SIZE))
        {
            sum += static_cast<quint8>(byte);
        }
        const std::array<NHash::Algorithm, KINDS> kinds{ NHash::Sha256, NHash::Sha384, NHash::Sha512 };
        hash = NHash::hash(mixed, kinds[static_cast<size_t>(sum % KINDS)]);
        last = static_cast<quint8>(mixed.back());
    }
    hash.truncate(LONG_KEY_SIZE);
    return hash;
}

[[nodiscard]] QByteArray MakeLongKey(const NPdfValue& map, const int revision, const QString& password)
{
    constexpr qsizetype MAX_PASSWORD = 127;
    constexpr qsizetype HASH_SIZE = 32;
    constexpr qsizetype SALT_SIZE = 8;
    constexpr qsizetype CHECK_SIZE = HASH_SIZE + 2 * SALT_SIZE;
    const QString plain = QString(password).remove(QChar(QChar::SoftHyphen)).normalized(QString::NormalizationForm_KC);
    const QByteArray bytes = plain.toUtf8().left(MAX_PASSWORD);
    const QByteArray user = map.Get("U").GetBytes().left(CHECK_SIZE);
    const QByteArray owner = map.Get("O").GetBytes().left(CHECK_SIZE);
    if(user.size() != CHECK_SIZE || owner.size() != CHECK_SIZE)
    {
        ThrowDamaged();
    }
    QByteArray key;
    const auto open = [&](const QByteArray& check, const QByteArray& packedKey, const QByteArray& userCheck)
    {
        if(key.isEmpty() && HashPassword(revision, bytes, check.sliced(HASH_SIZE, SALT_SIZE), userCheck) == check.first(HASH_SIZE))
        {
            key = ApplyAes(HashPassword(revision, bytes, check.sliced(HASH_SIZE + SALT_SIZE), userCheck), {}, packedKey, false).left(LONG_KEY_SIZE);
        }
    };
    open(user, map.Get("UE").GetBytes(), {});
    open(owner, map.Get("OE").GetBytes(), user);
    if(!key.isEmpty() && key.size() != LONG_KEY_SIZE)
    {
        ThrowDamaged();
    }
    return key;
}

}

NPdfCipher::NPdfCipher(const NPdfValue& settings, const QByteArray& fileId, const NFileReader& file)
    : settings(settings)
{
    const int version = static_cast<int>(settings.Get("V").GetInteger());
    const int revision = static_cast<int>(settings.Get("R").GetInteger());
    const bool isKnown = settings.Get("Filter").IsName("Standard") && version >= 1 && version <= SHA_REVISION && version != 3 && revision >= OLD_REVISION && revision <= LAST_REVISION;
    if(!isKnown)
    {
        ThrowUnsupported(QStringLiteral("PDF encryption with %1").arg(QString::fromLatin1(settings.Get("Filter").GetBytes())));
    }
    const bool isLong = revision >= SHA_REVISION;
    const auto makeKey = [&](const QString& password)
    {
        const QByteArray key = isLong ? MakeLongKey(settings, revision, password) : MakeOldKey(settings, revision, fileId, password);
        return key;
    };
    this->key = makeKey({});
    if(this->key.isEmpty())
    {
        this->key = makeKey(file.GetPassword());
    }
    if(this->key.isEmpty())
    {
        throw NArchiveError(NArchiveErrorKind::WRONG_PASSWORD);
    }
    this->hasPlainMetadata = settings.Get("EncryptMetadata").GetKind() == NPdfKind::TRUTH && !settings.Get("EncryptMetadata").IsTrue();
    if(version >= FILTER_REVISION)
    {
        this->textMethod = GetMethod(settings, settings.Get("StrF").GetBytes());
        this->streamMethod = GetMethod(settings, settings.Get("StmF").GetBytes());
    }
}

NPdfCipher::NMethod NPdfCipher::GetMethod(const NPdfValue& settings, const QByteArray& filter)
{
    const NPdfValue& method = settings.Get("CF").Get(filter).Get("CFM");
    NMethod result = NMethod::NONE;
    if(method.IsName("V2"))
    {
        result = NMethod::RC4;
    }
    else if(method.IsName("AESV2"))
    {
        result = NMethod::AES;
    }
    else if(method.IsName("AESV3"))
    {
        result = NMethod::AES_LONG;
    }
    return result;
}

bool NPdfCipher::HasPlainMetadata() const
{
    return this->hasPlainMetadata;
}

QByteArray NPdfCipher::GetFileFilter() const
{
    return this->settings.Get("EFF").GetBytes();
}

QByteArray NPdfCipher::DecryptText(const QByteArray& data, const quint32 object, const quint32 generation) const
{
    const QByteArray plain = Decrypt(data, object, generation, this->textMethod);
    return plain;
}

QByteArray NPdfCipher::DecryptStream(const QByteArray& data, const quint32 object, const quint32 generation, const QByteArray& filter) const
{
    const QByteArray plain = Decrypt(data, object, generation, filter.isEmpty() ? this->streamMethod : GetMethod(this->settings, filter));
    return plain;
}

QByteArray NPdfCipher::Decrypt(const QByteArray& data, const quint32 object, const quint32 generation, const NMethod method) const
{
    constexpr qsizetype MAX_KEY_SIZE = 16;
    constexpr unsigned BYTE_BITS = 8;
    if(method == NMethod::NONE)
    {
        return data;
    }
    QByteArray objectKey = this->key;
    if(method != NMethod::AES_LONG)
    {
        for(unsigned byte = 0; byte < 3; byte++)
        {
            objectKey += static_cast<char>(object >> byte * BYTE_BITS);
        }
        objectKey += static_cast<char>(generation);
        objectKey += static_cast<char>(generation >> BYTE_BITS);
        const qsizetype size = std::min(objectKey.size(), MAX_KEY_SIZE);
        objectKey += method == NMethod::AES ? QByteArrayLiteral("sAlT") : QByteArray();
        objectKey = NHash::hash(objectKey, NHash::Md5).first(size);
    }
    QByteArray plain;
    if(method == NMethod::RC4)
    {
        plain = ApplyRc4(objectKey, data);
    }
    else
    {
        if(objectKey.size() != MAX_KEY_SIZE && objectKey.size() != LONG_KEY_SIZE)
        {
            ThrowDamaged();
        }
        plain = ApplyAes(objectKey, data.left(BLOCK_SIZE), data.mid(BLOCK_SIZE), false);
        // The last byte tells how many bytes only fill up the last block.
        const qsizetype fill = plain.isEmpty() ? 0 : static_cast<quint8>(plain.back());
        plain.chop(fill <= BLOCK_SIZE ? fill : 0);
    }
    return plain;
}

}
