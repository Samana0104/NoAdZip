#include "NOfficeCipher.h"

#include <QCryptographicHash>
#include <QXmlStreamReader>
#include <QtEndian>

#include "NAes.h"
#include "NArchiveError.h"
#include "NBlockImage.h"
#include "NByteParser.h"

namespace NoAdZip
{

namespace
{

using NHash = QCryptographicHash;

constexpr quint64 SEGMENT_SIZE = 4096;

[[nodiscard]] QByteArray ToLe32(quint32 value)
{
    QByteArray bytes(sizeof(quint32), '\0');
    qToLittleEndian(value, bytes.data());
    return bytes;
}

[[nodiscard]] QByteArray ToUtf16(const QString& text)
{
    QByteArray bytes(text.size() * 2, '\0');
    qToLittleEndian<char16_t>(text.utf16(), text.size(), bytes.data());
    return bytes;
}

// Excel encrypts documents that are only protected against changes with this password, and opens them without asking.
[[nodiscard]] bool TryPasswords(const NFileReader& file, const std::function<bool(const QString&)>& tryPassword)
{
    const bool isOpen = tryPassword(QStringLiteral("VelvetSweatshop")) || tryPassword(file.GetPassword());
    return isOpen;
}

// Decrypts whole blocks. An empty vector means that the blocks are not chained.
[[nodiscard]] QByteArray DecryptBlocks(const NAes& aes, QByteArray data, const QByteArray& vector)
{
    data.chop(data.size() % static_cast<qsizetype>(NAes::BLOCK_SIZE));
    std::vector<NAes::NBlock> blocks(static_cast<size_t>(data.size()) / NAes::BLOCK_SIZE);
    std::memcpy(blocks.data(), data.constData(), static_cast<size_t>(data.size()));
    NAes::NBlock previous{};
    std::memcpy(previous.data(), vector.constData(), std::min<size_t>(previous.size(), static_cast<size_t>(vector.size())));
    if(!vector.isEmpty())
    {
        aes.DecryptChain(blocks, previous);
    }
    else
    {
        for(NAes::NBlock& block : blocks)
        {
            previous.fill(0);
            aes.DecryptChain({ &block, 1 }, previous);
        }
    }
    std::memcpy(data.data(), blocks.data(), static_cast<size_t>(data.size()));
    return data;
}

[[nodiscard]] QByteArray FitSize(QByteArray bytes, qsizetype size)
{
    constexpr char FILL = 0x36;
    bytes.resize(size, FILL);
    return bytes;
}

// Makes the password expensive to guess.
[[nodiscard]] QByteArray HashPassword(NHash::Algorithm algorithm, const QByteArray& salt, const QString& password, quint32 rounds)
{
    QByteArray hash = NHash::hash(salt + ToUtf16(password), algorithm);
    NHash hasher(algorithm);
    for(quint32 round = 0; round < rounds; round++)
    {
        hasher.reset();
        hasher.addData(ToLe32(round));
        hasher.addData(hash);
        hash = hasher.result();
    }
    return hash;
}

[[nodiscard]] NFileReaderPtr OpenSegments(const NFileReaderPtr& package, const QByteArray& key, std::function<QByteArray(quint64 segment)> makeVector)
{
    constexpr quint64 HEADER_SIZE = 8;
    const quint64 size = NByteParser(package->ReadBlock(0, HEADER_SIZE)).ReadLe64();
    if(size > package->GetSize() - HEADER_SIZE)
    {
        ThrowDamaged();
    }
    const auto aes = std::make_shared<NAes>(key);
    NFileReaderPtr file = NBlockImage::Open(package, size, SEGMENT_SIZE, [package, size, aes, makeVector = std::move(makeVector)](quint64 index)
                                            {
                                                const quint64 start = index * SEGMENT_SIZE;
                                                const QByteArray data = DecryptBlocks(*aes, package->Peek(HEADER_SIZE + start, SEGMENT_SIZE), makeVector(index));
                                                const quint64 count = std::min<quint64>({ SEGMENT_SIZE, size - start, static_cast<quint64>(data.size()) });
                                                std::vector<quint8> block(data.begin(), data.begin() + static_cast<qsizetype>(count));
                                                return block;
                                            });
    return file;
}

// The parameters of Office 2007
struct NHeader
{
    quint32 algorithm = 0;
    quint32 keyBits = 0;
    QByteArray salt;
    QByteArray verifier;
    QByteArray verifierHash;
};

[[nodiscard]] NHeader ReadHeader(NByteParser& parser)
{
    constexpr quint32 MAX_SALT_SIZE = 64;
    constexpr quint64 VERIFIER_SIZE = 16;
    parser.Skip(sizeof(quint32)); // flags
    const quint32 size = parser.ReadLe32();
    const quint64 end = parser.GetPos() + size;
    NHeader header;
    parser.Skip(2 * sizeof(quint32));
    header.algorithm = parser.ReadLe32();
    parser.Skip(sizeof(quint32)); // hash, which is always SHA-1
    header.keyBits = parser.ReadLe32();
    parser.Seek(end);
    const quint32 saltSize = parser.ReadLe32();
    if(saltSize > MAX_SALT_SIZE)
    {
        ThrowDamaged();
    }
    header.salt = parser.ReadBytes(saltSize);
    header.verifier = parser.ReadBytes(VERIFIER_SIZE);
    parser.Skip(sizeof(quint32));
    header.verifierHash = parser.ReadBytes(parser.GetLeft());
    return header;
}

[[nodiscard]] QByteArray MakeStandardKey(const NHeader& header, const QString& password)
{
    constexpr quint32 ROUNDS = 50000;
    constexpr qsizetype PAD_SIZE = 64;
    const QByteArray hash = NHash::hash(HashPassword(NHash::Sha1, header.salt, password, ROUNDS) + ToLe32(0), NHash::Sha1);
    QByteArray key;
    for(const char fill : { '\x36', '\x5C' })
    {
        QByteArray pad(PAD_SIZE, fill);
        for(qsizetype index = 0; index < hash.size(); index++)
        {
            pad[index] = static_cast<char>(pad[index] ^ hash[index]);
        }
        key += NHash::hash(pad, NHash::Sha1);
    }
    key.truncate(header.keyBits / 8);
    return key;
}

[[nodiscard]] NFileReaderPtr OpenStandard(NByteParser& parser, const NFileReaderPtr& package)
{
    constexpr quint32 AES_128 = 0x660E;
    constexpr quint32 AES_256 = 0x6610;
    constexpr qsizetype HASH_SIZE = 20;
    const NHeader header = ReadHeader(parser);
    if(header.algorithm < AES_128 || header.algorithm > AES_256 || (header.keyBits != 128 && header.keyBits != 192 && header.keyBits != 256))
    {
        ThrowUnsupported(QStringLiteral("Office encryption"));
    }
    QByteArray key;
    const bool isOpen = TryPasswords(*package, [&key, &header](const QString& password)
                                     {
                                         key = MakeStandardKey(header, password);
                                         const NAes aes(key);
                                         const QByteArray verifier = DecryptBlocks(aes, header.verifier, {});
                                         const QByteArray hash = DecryptBlocks(aes, header.verifierHash, {});
                                         const bool isRight = hash.size() >= HASH_SIZE && NHash::hash(verifier, NHash::Sha1) == hash.first(HASH_SIZE);
                                         return isRight;
                                     });
    if(!isOpen)
    {
        throw NArchiveError(NArchiveErrorKind::WRONG_PASSWORD);
    }
    NFileReaderPtr file = OpenSegments(package, key, [](quint64)
                                       {
                                           return QByteArray();
                                       });
    return file;
}

// The parameters since Office 2010, which are XML
struct NKeyData
{
    NHash::Algorithm algorithm = NHash::Sha1;
    qsizetype keySize = 0; // in bytes
    QByteArray salt;
    quint32 rounds = 0;
    QByteArray verifier;
    QByteArray verifierHash;
    QByteArray key;
};

[[nodiscard]] NKeyData ReadKeyData(const QXmlStreamAttributes& attributes)
{
    struct NAlgorithm
    {
        QLatin1StringView name;
        NHash::Algorithm algorithm;
    };
    static constexpr std::array ALGORITHMS{ NAlgorithm{ QLatin1StringView("SHA1"), NHash::Sha1 }, NAlgorithm{ QLatin1StringView("SHA256"), NHash::Sha256 }, NAlgorithm{ QLatin1StringView("SHA384"), NHash::Sha384 }, NAlgorithm{ QLatin1StringView("SHA512"), NHash::Sha512 } };
    constexpr quint32 MAX_ROUNDS = 10'000'000;
    const auto getBytes = [&attributes](QLatin1StringView name)
    {
        const QByteArray bytes = QByteArray::fromBase64(attributes.value(name).toLatin1());
        return bytes;
    };
    const QString hashName = attributes.value(QLatin1StringView("hashAlgorithm")).toString().remove(QLatin1Char('-'));
    const auto algorithm = std::ranges::find_if(ALGORITHMS, [&hashName](const NAlgorithm& candidate)
                                                {
                                                    return candidate.name == hashName;
                                                });
    NKeyData data;
    data.keySize = attributes.value(QLatin1StringView("keyBits")).toInt() / 8;
    data.rounds = attributes.value(QLatin1StringView("spinCount")).toUInt();
    const bool isKnown = algorithm != ALGORITHMS.end() && attributes.value(QLatin1StringView("cipherAlgorithm")) == QLatin1StringView("AES") && attributes.value(QLatin1StringView("cipherChaining")) == QLatin1StringView("ChainingModeCBC");
    if(!isKnown || (data.keySize != 16 && data.keySize != 24 && data.keySize != 32) || data.rounds > MAX_ROUNDS)
    {
        ThrowUnsupported(QStringLiteral("Office encryption"));
    }
    data.algorithm = algorithm->algorithm;
    data.salt = getBytes(QLatin1StringView("saltValue"));
    data.verifier = getBytes(QLatin1StringView("encryptedVerifierHashInput"));
    data.verifierHash = getBytes(QLatin1StringView("encryptedVerifierHashValue"));
    data.key = getBytes(QLatin1StringView("encryptedKeyValue"));
    return data;
}

[[nodiscard]] NFileReaderPtr OpenAgile(NByteParser& parser, const NFileReaderPtr& package)
{
    constexpr qsizetype BLOCK_SIZE = NAes::BLOCK_SIZE;
    parser.Skip(sizeof(quint32));
    QXmlStreamReader xml(parser.ReadBytes(parser.GetLeft()));
    std::optional<NKeyData> packageKey;
    std::optional<NKeyData> passwordKey;
    while(!xml.atEnd())
    {
        xml.readNext();
        if(xml.isStartElement() && xml.name() == QLatin1StringView("keyData"))
        {
            packageKey = ReadKeyData(xml.attributes());
        }
        else if(xml.isStartElement() && xml.name() == QLatin1StringView("encryptedKey") && !passwordKey)
        {
            passwordKey = ReadKeyData(xml.attributes());
        }
    }
    if(!packageKey || !passwordKey || packageKey->salt.isEmpty() || passwordKey->salt.isEmpty())
    {
        ThrowDamaged();
    }

    QByteArray key;
    const bool isOpen = TryPasswords(*package, [&key, &passwordKey](const QString& password)
                                     {
                                         const QByteArray hash = HashPassword(passwordKey->algorithm, passwordKey->salt, password, passwordKey->rounds);
                                         const auto decrypt = [&passwordKey, &hash](const QByteArray& data, const QByteArray& purpose)
                                         {
                                             const NAes aes(FitSize(NHash::hash(hash + purpose, passwordKey->algorithm), passwordKey->keySize));
                                             const QByteArray plain = DecryptBlocks(aes, data, FitSize(passwordKey->salt, BLOCK_SIZE));
                                             return plain;
                                         };
                                         const QByteArray verifier = decrypt(passwordKey->verifier, QByteArrayLiteral("\xFE\xA7\xD2\x76\x3B\x4B\x9E\x79"));
                                         const QByteArray verifierHash = decrypt(passwordKey->verifierHash, QByteArrayLiteral("\xD7\xAA\x0F\x6D\x30\x61\x34\x4E"));
                                         key = decrypt(passwordKey->key, QByteArrayLiteral("\x14\x6E\x0B\xE7\xAB\xAC\xD0\xD6"));
                                         return !verifierHash.isEmpty() && verifierHash.startsWith(NHash::hash(verifier, passwordKey->algorithm));
                                     });
    if(!isOpen)
    {
        throw NArchiveError(NArchiveErrorKind::WRONG_PASSWORD);
    }
    if(key.size() < packageKey->keySize)
    {
        ThrowDamaged();
    }
    NFileReaderPtr file = OpenSegments(package, key.first(packageKey->keySize), [data = *packageKey](quint64 segment)
                                       {
                                           const QByteArray vector = FitSize(NHash::hash(data.salt + ToLe32(static_cast<quint32>(segment)), data.algorithm), BLOCK_SIZE);
                                           return vector;
                                       });
    return file;
}

}

NFileReaderPtr NOfficePackageCipher::Open(const NFileReader& info, const NFileReaderPtr& package)
{
    constexpr quint64 MAX_INFO_SIZE = 1024 * 1024;
    constexpr quint16 AGILE = 4;
    constexpr quint16 STANDARD = 2;
    NByteParser parser(info.ReadBlock(0, std::min(info.GetSize(), MAX_INFO_SIZE)));
    parser.Skip(sizeof(quint16));
    const quint16 version = parser.ReadLe16();
    if(version != AGILE && version != STANDARD)
    {
        ThrowUnsupported(QStringLiteral("Office encryption"));
    }
    NFileReaderPtr file = version == AGILE ? OpenAgile(parser, package) : OpenStandard(parser, package);
    return file;
}

NOfficeRecordCipher::NOfficeRecordCipher(const QByteArray& header, const NFileReader& file)
{
    constexpr quint32 RC4 = 0x6801;
    constexpr quint32 DEFAULT_BITS = 40;
    constexpr quint32 MAX_BITS = 128;
    constexpr quint64 PART_SIZE = 16;
    constexpr quint64 HASH_SIZE = 20;
    NByteParser parser(header);
    const quint16 major = parser.ReadLe16();
    const quint16 minor = parser.ReadLe16();
    NHeader parameters;
    if(major == 1 && minor == 1)
    {
        this->isOldMethod = true;
        parameters.salt = parser.ReadBytes(PART_SIZE);
        parameters.verifier = parser.ReadBytes(PART_SIZE);
        parameters.verifierHash = parser.ReadBytes(PART_SIZE);
    }
    else
    {
        parameters = ReadHeader(parser);
        const quint32 bits = parameters.keyBits == 0 ? DEFAULT_BITS : parameters.keyBits;
        if(minor != 2 || parameters.algorithm != RC4 || bits > MAX_BITS)
        {
            ThrowUnsupported(QStringLiteral("Office encryption"));
        }
        this->keySize = bits / 8;
        parameters.verifierHash.truncate(HASH_SIZE);
    }
    const bool isOpen = TryPasswords(file, [this, &parameters](const QString& password)
                                     {
                                         const bool isRight = SetPassword(password, parameters.salt, parameters.verifier, parameters.verifierHash);
                                         return isRight;
                                     });
    if(!isOpen)
    {
        throw NArchiveError(NArchiveErrorKind::WRONG_PASSWORD);
    }
}

bool NOfficeRecordCipher::SetPassword(const QString& password, const QByteArray& salt, const QByteArray& verifier, const QByteArray& verifierHash)
{
    constexpr qsizetype OLD_KEY_SIZE = 5;
    constexpr int REPEATS = 16;
    if(this->isOldMethod)
    {
        const QByteArray hash = NHash::hash(ToUtf16(password), NHash::Md5).first(OLD_KEY_SIZE);
        this->baseKey = NHash::hash((hash + salt).repeated(REPEATS), NHash::Md5).first(OLD_KEY_SIZE);
    }
    else
    {
        this->baseKey = NHash::hash(salt + ToUtf16(password), NHash::Sha1);
    }
    QByteArray data = verifier + verifierHash;
    MakeCipher(0).Apply({ reinterpret_cast<quint8*>(data.data()), static_cast<size_t>(data.size()) });
    const bool isRight = NHash::hash(data.first(verifier.size()), this->isOldMethod ? NHash::Md5 : NHash::Sha1) == data.sliced(verifier.size());
    return isRight;
}

NRc4 NOfficeRecordCipher::MakeCipher(quint32 block) const
{
    constexpr qsizetype WEAK_KEY_SIZE = 5;
    constexpr qsizetype FULL_KEY_SIZE = 16;
    QByteArray key = NHash::hash(this->baseKey + ToLe32(block), this->isOldMethod ? NHash::Md5 : NHash::Sha1);
    if(!this->isOldMethod)
    {
        key.truncate(this->keySize);
        if(this->keySize == WEAK_KEY_SIZE)
        {
            key.resize(FULL_KEY_SIZE, '\0');
        }
    }
    return NRc4(key);
}

void NOfficeRecordCipher::Decrypt(QByteArray& data, qsizetype blockSize) const
{
    const std::span<quint8> bytes(reinterpret_cast<quint8*>(data.data()), static_cast<size_t>(data.size()));
    for(qsizetype start = 0; start < data.size(); start += blockSize)
    {
        const qsizetype count = std::min(blockSize, data.size() - start);
        MakeCipher(static_cast<quint32>(start / blockSize)).Apply(bytes.subspan(static_cast<size_t>(start), static_cast<size_t>(count)));
    }
}

}
