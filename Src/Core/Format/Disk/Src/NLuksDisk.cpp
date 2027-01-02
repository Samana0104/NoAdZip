#include "NLuksDisk.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtEndian>

#include "NArchiveError.h"
#include "NArgon2.h"
#include "NByteParser.h"
#include "NDiskCipher.h"
#include "NFuzzMode.h"
#include "NKeyMaker.h"

namespace NoAdZip
{

namespace
{

using NHash = QCryptographicHash;

constexpr QByteArrayView MAGIC{ "LUKS\xBA\xBE", 6 };
constexpr quint64 SECTOR = NSectorCipher::SECTOR_SIZE;
constexpr qsizetype MAX_KEY_SIZE = 64;

NHash::Algorithm FindHash(const QString& name)
{
    const QHash<QString, NHash::Algorithm> names{ { QStringLiteral("sha1"), NHash::Sha1 }, { QStringLiteral("sha224"), NHash::Sha224 }, { QStringLiteral("sha256"), NHash::Sha256 }, { QStringLiteral("sha384"), NHash::Sha384 }, { QStringLiteral("sha512"), NHash::Sha512 }, { QStringLiteral("sha3-256"), NHash::Sha3_256 }, { QStringLiteral("sha3-512"), NHash::Sha3_512 } };
    const auto found = names.constFind(name.toLower());
    if(found == names.constEnd())
    {
        ThrowUnsupported(QStringLiteral("LUKS with %1").arg(name));
    }
    return *found;
}

// name: such as "aes-xts-plain64"
std::shared_ptr<const NDiskCipher> MakeCipher(const QString& name, const QByteArray& key, const size_t sectorSize)
{
    const QHash<QString, NDiskCipher::NMode> modes{ { QStringLiteral("aes-xts-plain64"), NDiskCipher::NMode::XTS }, { QStringLiteral("aes-xts-plain"), NDiskCipher::NMode::XTS }, { QStringLiteral("aes-cbc-plain"), NDiskCipher::NMode::CHAIN_NUMBER }, { QStringLiteral("aes-cbc-plain64"), NDiskCipher::NMode::CHAIN_NUMBER }, { QStringLiteral("aes-cbc-essiv:sha256"), NDiskCipher::NMode::CHAIN_HASHED } };
    const auto mode = modes.constFind(name.toLower());
    if(mode == modes.constEnd())
    {
        ThrowUnsupported(QStringLiteral("LUKS with %1").arg(name));
    }
    std::shared_ptr<const NDiskCipher> cipher = std::make_shared<const NDiskCipher>(*mode, key, sectorSize);
    return cipher;
}

QByteArray MakePbkdf2(const NHash::Algorithm hash, const QByteArray& password, const QByteArray& salt, const qint64 rounds, const qsizetype size)
{
    constexpr qint64 MAX_ROUNDS = 100'000'000;
    if(rounds <= 0 || rounds > MAX_ROUNDS || size <= 0 || size > MAX_KEY_SIZE)
    {
        ThrowDamaged();
    }
    const QByteArray key = NKeyMaker::MakePbkdf2(hash, password, salt, IS_FUZZING ? 1 : static_cast<int>(rounds), size);
    return key;
}

// The key is stored in many pieces that are all needed, so that deleting a part of them is enough to destroy it.
QByteArray JoinPieces(const QByteArray& pieces, const qsizetype keySize, const NHash::Algorithm algorithm)
{
    const qsizetype hashSize = NHash::hashLength(algorithm);
    QByteArray key(keySize, '\0');
    for(qsizetype pos = 0; pos + keySize <= pieces.size(); pos += keySize)
    {
        for(qsizetype index = 0; index < keySize; index++)
        {
            key[index] = static_cast<char>(key.at(index) ^ pieces.at(pos + index));
        }
        if(pos + keySize * 2 > pieces.size())
        {
            break; // The last piece is not mixed.
        }
        QByteArray mixed;
        for(quint32 number = 0; mixed.size() < keySize; number++)
        {
            std::array<char, sizeof(number)> bytes;
            qToBigEndian(number, bytes.data());
            mixed += NHash::hash(QByteArrayView(bytes).toByteArray() + key.mid(mixed.size(), hashSize), algorithm);
        }
        key = mixed.first(keySize);
    }
    return key;
}

// A place that holds the key, encrypted with one password
struct NSlot
{
    std::function<QByteArray(const QByteArray& password)> makeKey;
    QString cipher;
    quint64 offset = 0;
    quint32 pieces = 0;
    qsizetype keySize = 0;
    NHash::Algorithm pieceHash = NHash::Sha256;
};

QByteArray OpenSlot(const NFileReaderPtr& file, const NSlot& slot, const QByteArray& password)
{
    constexpr quint32 MAX_PIECES = 65536;
    if(slot.keySize <= 0 || slot.keySize > MAX_KEY_SIZE || slot.pieces == 0 || slot.pieces > MAX_PIECES)
    {
        ThrowDamaged();
    }
    const quint64 size = static_cast<quint64>(slot.keySize) * slot.pieces;
    const QByteArray slotKey = slot.makeKey(password);
    const NFileReaderPtr plain = NDiskCipher::Open(MakeCipher(slot.cipher, slotKey, SECTOR), file, { slot.offset, (size + SECTOR - 1) / SECTOR * SECTOR });
    const QByteArray key = JoinPieces(plain->ReadBlock(0, size), slot.keySize, slot.pieceHash);
    return key;
}

NFileReaderPtr OpenFirst(const NFileReaderPtr& file)
{
    constexpr quint64 NAME_SIZE = 32;
    constexpr quint64 DIGEST_SIZE = 20;
    constexpr quint64 SALT_SIZE = 32;
    constexpr quint64 ID_SIZE = 40;
    constexpr quint64 HEAD_SIZE = 592;
    constexpr quint32 SLOT_USED = 0x00AC71F3;
    constexpr int SLOTS = 8;
    NByteParser head(file->ReadBlock(0, HEAD_SIZE));
    head.Skip(MAGIC.size() + sizeof(quint16));
    const auto readName = [&head]
    {
        const QByteArray bytes = head.ReadBytes(NAME_SIZE);
        return QString::fromLatin1(bytes.first(std::max<qsizetype>(bytes.indexOf('\0'), 0)));
    };
    const QString cipher = readName();
    const QString mode = readName();
    const NHash::Algorithm hash = FindHash(readName());
    const quint64 offset = quint64{ head.ReadBe32() } * SECTOR;
    const qsizetype keySize = static_cast<qsizetype>(head.ReadBe32());
    const QByteArray digest = head.ReadBytes(DIGEST_SIZE);
    const QByteArray digestSalt = head.ReadBytes(SALT_SIZE);
    const quint32 digestRounds = head.ReadBe32();
    head.Skip(ID_SIZE);
    const QString name = cipher + QLatin1Char('-') + mode;
    static_cast<void>(MakeCipher(name, QByteArray(MAX_KEY_SIZE / 2, '\0'), SECTOR)); // Do not ask for a password in vain.
    const QByteArray password = file->GetPassword().toUtf8();
    QByteArray key;
    for(int index = 0; index < SLOTS && key.isEmpty(); index++)
    {
        const bool isUsed = head.ReadBe32() == SLOT_USED;
        const quint32 rounds = head.ReadBe32();
        const QByteArray salt = head.ReadBytes(SALT_SIZE);
        NSlot slot;
        slot.offset = quint64{ head.ReadBe32() } * SECTOR;
        slot.pieces = head.ReadBe32();
        slot.keySize = keySize;
        slot.cipher = name;
        slot.pieceHash = hash;
        slot.makeKey = [hash, salt, rounds, keySize](const QByteArray& text)
        {
            const QByteArray slotKey = MakePbkdf2(hash, text, salt, rounds, keySize);
            return slotKey;
        };
        if(isUsed)
        {
            const QByteArray found = OpenSlot(file, slot, password);
            key = MakePbkdf2(hash, found, digestSalt, digestRounds, static_cast<qsizetype>(DIGEST_SIZE)) == digest || IS_FUZZING ? found : QByteArray();
        }
    }
    if(key.isEmpty())
    {
        throw NArchiveError(NArchiveErrorKind::WRONG_PASSWORD);
    }
    if(offset > file->GetSize())
    {
        ThrowDamaged();
    }
    NFileReaderPtr plain = NDiskCipher::Open(MakeCipher(name, key, SECTOR), file, { offset, file->GetSize() - offset });
    return plain;
}

QByteArray GetBytes(const QJsonObject& object, const QString& name)
{
    return QByteArray::fromBase64(object.value(name).toString().toLatin1());
}

NSlot ReadSlot(const QJsonObject& object)
{
    const QJsonObject area = object.value(QStringLiteral("area")).toObject();
    const QJsonObject pieces = object.value(QStringLiteral("af")).toObject();
    const QJsonObject maker = object.value(QStringLiteral("kdf")).toObject();
    NSlot slot;
    slot.keySize = object.value(QStringLiteral("key_size")).toInt();
    slot.offset = area.value(QStringLiteral("offset")).toString().toULongLong();
    slot.cipher = area.value(QStringLiteral("encryption")).toString();
    slot.pieces = static_cast<quint32>(pieces.value(QStringLiteral("stripes")).toInt());
    slot.pieceHash = FindHash(pieces.value(QStringLiteral("hash")).toString());
    const qsizetype size = area.value(QStringLiteral("key_size")).toInt();
    const QByteArray salt = GetBytes(maker, QStringLiteral("salt"));
    const QString kind = maker.value(QStringLiteral("type")).toString();
    if(kind == QStringLiteral("pbkdf2"))
    {
        slot.makeKey = [hash = FindHash(maker.value(QStringLiteral("hash")).toString()), salt, rounds = maker.value(QStringLiteral("iterations")).toInteger(), size](const QByteArray& password)
        {
            const QByteArray key = MakePbkdf2(hash, password, salt, rounds, size);
            return key;
        };
    }
    else if(kind == QStringLiteral("argon2id") || kind == QStringLiteral("argon2i"))
    {
        NArgon2::NSettings settings;
        settings.kind = kind.endsWith(QLatin1Char('d')) ? NArgon2::NKind::MIXED : NArgon2::NKind::INDEPENDENT;
        settings.passes = static_cast<quint32>(maker.value(QStringLiteral("time")).toInt());
        settings.memory = static_cast<quint32>(maker.value(QStringLiteral("memory")).toInt());
        settings.lanes = static_cast<quint32>(maker.value(QStringLiteral("cpus")).toInt());
        slot.makeKey = [settings, salt, size](const QByteArray& password)
        {
            const QByteArray key = NArgon2::MakeKey(password, salt, settings, size);
            return key;
        };
    }
    else
    {
        ThrowUnsupported(QStringLiteral("LUKS with %1").arg(kind));
    }
    return slot;
}

NFileReaderPtr OpenSecond(const NFileReaderPtr& file)
{
    constexpr quint64 HEAD_SIZE = 4096;
    constexpr quint64 MAX_TEXT = 8 * 1024 * 1024;
    NByteParser head(file->ReadBlock(0, HEAD_SIZE));
    head.Skip(MAGIC.size() + sizeof(quint16));
    const quint64 textEnd = head.ReadBe64();
    if(textEnd <= HEAD_SIZE || textEnd > MAX_TEXT)
    {
        ThrowDamaged();
    }
    const QByteArray text = file->ReadBlock(HEAD_SIZE, textEnd - HEAD_SIZE);
    const QJsonObject all = QJsonDocument::fromJson(text.first(std::max<qsizetype>(text.indexOf('\0'), 0))).object();
    const QJsonObject segments = all.value(QStringLiteral("segments")).toObject();
    const QJsonObject segment = segments.value(QStringLiteral("0")).toObject();
    const QString cipher = segment.value(QStringLiteral("encryption")).toString();
    if(segments.size() != 1 || segment.value(QStringLiteral("type")).toString() != QStringLiteral("crypt") || segment.contains(QStringLiteral("integrity")))
    {
        ThrowUnsupported(QStringLiteral("LUKS 2 with checksums or in the middle of a change"));
    }
    const int sectorSize = segment.value(QStringLiteral("sector_size")).toInt();
    const quint64 offset = segment.value(QStringLiteral("offset")).toString().toULongLong();
    const QString sizeText = segment.value(QStringLiteral("size")).toString();
    const quint64 left = file->GetSize() - std::min(offset, file->GetSize());
    const quint64 size = sizeText == QStringLiteral("dynamic") ? left : sizeText.toULongLong();
    static_cast<void>(MakeCipher(cipher, QByteArray(MAX_KEY_SIZE / 2, '\0'), SECTOR)); // Do not ask for a password in vain.

    const QByteArray password = file->GetPassword().toUtf8();
    const QJsonObject places = all.value(QStringLiteral("keyslots")).toObject();
    const QJsonObject digests = all.value(QStringLiteral("digests")).toObject();
    QByteArray key;
    for(const QJsonValue& item : digests)
    {
        const QJsonObject digest = item.toObject();
        const QJsonArray names = digest.value(QStringLiteral("keyslots")).toArray();
        if(!digest.value(QStringLiteral("segments")).toArray().contains(QStringLiteral("0")))
        {
            continue;
        }
        const QByteArray expected = GetBytes(digest, QStringLiteral("digest"));
        for(const QJsonValue& name : names)
        {
            const QJsonObject place = places.value(name.toString()).toObject();
            if(!key.isEmpty() || place.value(QStringLiteral("type")).toString() != QStringLiteral("luks2"))
            {
                continue;
            }
            const QByteArray found = OpenSlot(file, ReadSlot(place), password);
            const QByteArray check = MakePbkdf2(FindHash(digest.value(QStringLiteral("hash")).toString()), found, GetBytes(digest, QStringLiteral("salt")), digest.value(QStringLiteral("iterations")).toInteger(), expected.size());
            key = check == expected || IS_FUZZING ? found : QByteArray();
        }
    }
    if(key.isEmpty())
    {
        throw NArchiveError(NArchiveErrorKind::WRONG_PASSWORD);
    }
    const quint64 place = segment.value(QStringLiteral("iv_tweak")).toString().toULongLong() * SECTOR;
    NFileReaderPtr plain = NDiskCipher::Open(MakeCipher(cipher, key, static_cast<size_t>(std::max(sectorSize, 0))), file, { offset, std::min(size, left) }, place);
    return plain;
}

}

bool NLuksDisk::IsMatch(const NFileReader& file)
{
    return file.Peek(0, static_cast<size_t>(MAGIC.size())) == MAGIC;
}

NFileReaderPtr NLuksDisk::Open(const NFileReaderPtr& file)
{
    constexpr quint64 VERSION_SIZE = sizeof(quint16);
    NByteParser parser(file->ReadBlock(static_cast<quint64>(MAGIC.size()), VERSION_SIZE));
    const quint16 version = parser.ReadBe16();
    if(version != 1 && version != 2)
    {
        ThrowUnsupported(QStringLiteral("LUKS %1").arg(version));
    }
    NFileReaderPtr plain = version == 1 ? OpenFirst(file) : OpenSecond(file);
    return plain;
}

}
