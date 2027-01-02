#include "NPgpCipher.h"

#include <QMessageAuthenticationCode>
#include <QtEndian>

#include "NArchiveError.h"
#include "NArgon2.h"
#include "NBlockSource.h"
#include "NByteParser.h"
#include "NCast5.h"
#include "NFeedbackSource.h"
#include "NFileSource.h"
#include "NFuzzMode.h"
#include "NMemorySource.h"
#include "NOcb.h"
#include "NRipemd160.h"
#include "NSmallFeedbackSource.h"
#include "NTripleDes.h"

namespace NoAdZip
{

namespace
{

constexpr quint8 TRIPLE_DES = 2;
constexpr quint8 CAST5 = 3;
constexpr quint8 AES128 = 7;
constexpr quint8 AES192 = 8;
constexpr quint8 OCB = 2;
constexpr quint8 HEAD_BITS = 0xC0; // of packets in the new form
constexpr qsizetype SHA1_SIZE = 20;

QString GetName(const quint8 method)
{
    static const QStringList NAMES{ QString(), QStringLiteral("IDEA"), QStringLiteral("3DES"), QStringLiteral("CAST5"), QStringLiteral("Blowfish"), QString(), QString(), QStringLiteral("AES-128"),
                                    QStringLiteral("AES-192"), QStringLiteral("AES-256"), QStringLiteral("Twofish"), QStringLiteral("Camellia-128"), QStringLiteral("Camellia-192"), QStringLiteral("Camellia-256") };
    const QString name = NAMES.value(method);
    return name.isEmpty() ? QStringLiteral("OpenPGP %1").arg(method) : name;
}

qsizetype GetBlockSize(const quint8 method)
{
    constexpr qsizetype LARGE = 16;
    return method == TRIPLE_DES || method == CAST5 ? static_cast<qsizetype>(NSmallCipher::BLOCK_SIZE) : LARGE;
}

std::optional<QCryptographicHash::Algorithm> GetHash(const quint8 number)
{
    std::optional<QCryptographicHash::Algorithm> algorithm;
    switch(number)
    {
    case 1:
        algorithm = QCryptographicHash::Md5;
        break;
    case 2:
        algorithm = QCryptographicHash::Sha1;
        break;
    case NPgpCipher::SHA256:
        algorithm = QCryptographicHash::Sha256;
        break;
    case 9:
        algorithm = QCryptographicHash::Sha384;
        break;
    case 10:
        algorithm = QCryptographicHash::Sha512;
        break;
    case 11:
        algorithm = QCryptographicHash::Sha224;
        break;
    default:
        break;
    }
    return algorithm;
}

// HKDF with SHA-256 (RFC 5869)
QByteArray Derive(const QByteArray& secret, const QByteArray& salt, const QByteArray& purpose, const qsizetype size)
{
    constexpr qsizetype HASH_SIZE = 32;
    const QByteArray key = QMessageAuthenticationCode::hash(secret, salt.isEmpty() ? QByteArray(HASH_SIZE, '\0') : salt, QCryptographicHash::Sha256);
    QByteArray result;
    QByteArray block;
    for(char number = 1; result.size() < size; number++)
    {
        block = QMessageAuthenticationCode::hash(block + purpose + number, key, QCryptographicHash::Sha256);
        result += block;
    }
    result.truncate(size);
    return result;
}

// Keeps back the last bytes of the data, which are its SHA-1, and checks them.
class NHashedSource final : public NByteSource
{
public:
    NHashedSource(NSourcePtr source, const QByteArray& start)
        : source(std::move(source))
        , hash(QCryptographicHash::Sha1)
    {
        this->hash.addData(start);
    }

    [[nodiscard]] size_t Read(quint8* out, const size_t size) override
    {
        constexpr qsizetype STEP = 64 * 1024;
        constexpr qsizetype TAIL = 2 + SHA1_SIZE;
        while(!this->isAtEnd && this->data.size() - this->pos <= TAIL)
        {
            this->data.remove(0, this->pos);
            this->pos = 0;
            const qsizetype old = this->data.size();
            this->data.resize(old + STEP);
            const size_t count = this->source->ReadFully(reinterpret_cast<quint8*>(this->data.data() + old), STEP);
            this->data.resize(old + static_cast<qsizetype>(count));
            this->isAtEnd = count < static_cast<size_t>(STEP);
        }
        const qsizetype left = this->data.size() - this->pos - TAIL;
        if(left < 0)
        {
            ThrowDamaged();
        }
        const qsizetype count = std::min(left, static_cast<qsizetype>(std::min<size_t>(size, STEP)));
        std::memcpy(out, this->data.constData() + this->pos, static_cast<size_t>(count));
        this->hash.addData(QByteArrayView(this->data).sliced(this->pos, count));
        this->pos += count;
        if(count == left && this->isAtEnd && !this->isChecked)
        {
            this->isChecked = true;
            this->hash.addData(QByteArrayView(this->data).sliced(this->pos, 2));
            if(!IS_FUZZING && this->hash.result() != this->data.last(SHA1_SIZE))
            {
                throw NArchiveError(NArchiveErrorKind::CHECKSUM);
            }
        }
        return static_cast<size_t>(count);
    }

private:
    NSourcePtr source;
    QCryptographicHash hash;
    QByteArray data;
    qsizetype pos = 0;
    bool isAtEnd = false;
    bool isChecked = false;
};

}

NPgpCipher::NPgpCipher(QString password)
    : password(std::move(password))
{
}

qsizetype NPgpCipher::GetKeySize(const quint8 method)
{
    qsizetype size = 0;
    switch(method)
    {
    case TRIPLE_DES:
        size = NTripleDes::KEY_SIZE;
        break;
    case CAST5:
        size = NCast5::KEY_SIZE;
        break;
    case AES128:
        size = 16;
        break;
    case AES192:
        size = 24;
        break;
    case AES256:
        size = 32;
        break;
    default:
        break; // other ciphers
    }
    return size;
}

quint64 NPgpCipher::GetHashedSize(const quint8 code)
{
    constexpr quint64 BASE = 16;
    constexpr int SHIFT = 6;
    return (BASE + (code & 0xF)) << ((code >> 4) + SHIFT);
}

QByteArray NPgpCipher::HashPassword(const QCryptographicHash::Algorithm algorithm, const QByteArray& password, const QByteArray& salt, const quint64 size, const qsizetype keySize)
{
    constexpr qsizetype STEP = 64 * 1024;
    const QByteArray once = salt + password;
    const quint64 wanted = std::max<quint64>(size, static_cast<quint64>(once.size()));
    // Whole repetitions, so that each step starts at the beginning
    const QByteArray many = once.repeated(once.isEmpty() ? 0 : std::max<qsizetype>(1, STEP / once.size()));
    QByteArray key;
    for(qsizetype zeros = 0; key.size() < keySize; zeros++)
    {
        QCryptographicHash hash(algorithm);
        hash.addData(QByteArray(zeros, '\0'));
        for(quint64 left = many.isEmpty() ? 0 : wanted; left > 0;)
        {
            const quint64 count = std::min(left, static_cast<quint64>(many.size()));
            hash.addData(QByteArrayView(many).first(static_cast<qsizetype>(count)));
            left -= count;
        }
        key += hash.result();
    }
    key.truncate(keySize);
    return key;
}

void NPgpCipher::AddSession(const QByteArray& packet)
{
    constexpr quint8 OLD_VERSION = 4;
    constexpr quint8 NEW_VERSION = 6; // GnuPG has its own version between them.
    constexpr quint8 SALTED = 1;
    constexpr quint8 REPEATED = 3;
    constexpr quint8 ARGON2 = 4;
    constexpr quint64 SALT_SIZE = 8;
    constexpr quint64 ARGON2_SALT_SIZE = 16;
    constexpr quint8 MAX_MEMORY_BITS = 21;
    NByteParser parser(packet);
    const quint8 version = parser.ReadU8();
    if(version < OLD_VERSION || version > NEW_VERSION)
    {
        this->problem = QStringLiteral("OpenPGP session %1").arg(version);
        return;
    }
    const bool isSealed = version > OLD_VERSION;
    parser.Skip(version == NEW_VERSION ? 1 : 0);
    const quint8 method = parser.ReadU8();
    const quint8 mode = isSealed ? parser.ReadU8() : 0;
    parser.Skip(version == NEW_VERSION ? 1 : 0);
    const qsizetype keySize = GetKeySize(method);
    const quint8 kind = parser.ReadU8();
    if(keySize == 0 || (isSealed && mode != OCB))
    {
        this->problem = keySize == 0 ? GetName(method) : QStringLiteral("OpenPGP EAX/GCM");
        return;
    }
    QByteArray key;
    const QByteArray secret = this->password.toUtf8();
    if(kind == ARGON2)
    {
        const QByteArray salt = parser.ReadBytes(ARGON2_SALT_SIZE);
        NArgon2::NSettings settings;
        settings.passes = parser.ReadU8();
        settings.lanes = parser.ReadU8();
        const quint8 memoryBits = parser.ReadU8();
        if(settings.passes == 0 || settings.lanes == 0 || memoryBits > MAX_MEMORY_BITS)
        {
            ThrowDamaged();
        }
        settings.memory = IS_FUZZING ? settings.lanes * 8 : 1U << memoryBits;
        settings.passes = IS_FUZZING ? 1 : settings.passes;
        constexpr qsizetype MIN_KEY = 32;
        key = NArgon2::MakeKey(secret, salt, settings, MIN_KEY).first(keySize);
    }
    else
    {
        const quint8 hashNumber = parser.ReadU8();
        const std::optional<QCryptographicHash::Algorithm> hash = GetHash(hashNumber);
        if(!hash || kind > REPEATED || kind == 2)
        {
            this->problem = QStringLiteral("OpenPGP password hash %1").arg(hashNumber);
            return;
        }
        const QByteArray salt = kind >= SALTED ? parser.ReadBytes(SALT_SIZE) : QByteArray();
        const quint64 size = kind == REPEATED && !IS_FUZZING ? GetHashedSize(parser.ReadU8()) : 0;
        parser.Skip(kind == REPEATED && IS_FUZZING ? 1 : 0);
        key = HashPassword(*hash, secret, salt, size, keySize);
    }
    if(isSealed)
    {
        const QByteArray nonce = parser.ReadBytes(static_cast<quint64>(NOcb::NONCE_SIZE));
        const QByteArray sealed = parser.ReadBytes(parser.GetLeft());
        const std::array<char, 4> signedHead{ static_cast<char>(HEAD_BITS | static_cast<quint8>(NPgpKind::PASSWORD_SESSION)), static_cast<char>(version), static_cast<char>(method), static_cast<char>(mode) };
        const QByteArray extra(signedHead.data(), signedHead.size());
        key = version == NEW_VERSION ? Derive(key, QByteArray(), extra, keySize) : key;
        const std::optional<QByteArray> session = NOcb(key).Decrypt(sealed, nonce, extra);
        if(session)
        {
            this->keys.push_back({ method, *session });
        }
        else if(IS_FUZZING)
        {
            this->keys.push_back({ method, key });
        }
    }
    else if(parser.GetLeft() > 0)
    {
        // The key of the data is encrypted with the one from the password.
        QByteArray session(static_cast<qsizetype>(parser.GetLeft()), '\0');
        OpenFeedback(std::make_unique<NMemorySource>(parser.ReadBytes(parser.GetLeft())), { method, key }, QByteArray())->ReadExact(reinterpret_cast<quint8*>(session.data()), static_cast<size_t>(session.size()));
        const quint8 dataMethod = static_cast<quint8>(session.front());
        if(GetKeySize(dataMethod) != 0 && GetKeySize(dataMethod) == session.size() - 1)
        {
            this->keys.push_back({ dataMethod, session.sliced(1) });
        }
    }
    else
    {
        this->keys.push_back({ method, key });
    }
}

NSourcePtr NPgpCipher::OpenFeedback(NSourcePtr source, const NKey& key, const QByteArray& startBlock)
{
    NSourcePtr plain;
    if(key.method == TRIPLE_DES || key.method == CAST5)
    {
        std::shared_ptr<const NSmallCipher> cipher;
        if(key.method == CAST5)
        {
            cipher = std::make_shared<NCast5>(key.bytes);
        }
        else
        {
            cipher = std::make_shared<NTripleDes>(key.bytes);
        }
        const quint64 start = startBlock.isEmpty() ? 0 : qFromBigEndian<quint64>(startBlock.constData());
        plain = std::make_unique<NSmallFeedbackSource>(std::move(source), std::move(cipher), start);
    }
    else
    {
        plain = std::make_unique<NFeedbackSource>(std::move(source), key.bytes, startBlock);
    }
    return plain;
}

std::function<NSourcePtr()> NPgpCipher::Open(const NFileReaderPtr& data, const NPgpKind kind)
{
    constexpr quint64 VERSION_SIZE = 1;
    const bool isSigned = kind == NPgpKind::SIGNED_ENCRYPTED;
    const bool isSealed = kind == NPgpKind::SEALED_ENCRYPTED || (isSigned && data->ReadBlock(0, VERSION_SIZE)[0] == 2);
    std::function<NSourcePtr()> open;
    for(size_t index = 0; index < this->keys.size() && !open; index++)
    {
        const NKey& key = this->keys[index];
        if(isSealed)
        {
            open = OpenSealed(data, kind, key);
            continue;
        }
        // The data starts with a random block, and the last two bytes of it again.
        const quint64 offset = isSigned ? VERSION_SIZE : 0;
        const qsizetype blockSize = GetBlockSize(key.method);
        const qsizetype headSize = blockSize + 2;
        const QByteArray packed = data->ReadBlock(offset, static_cast<quint64>(headSize));
        QByteArray head(headSize, '\0');
        OpenFeedback(std::make_unique<NMemorySource>(packed), key, QByteArray())->ReadExact(reinterpret_cast<quint8*>(head.data()), static_cast<size_t>(headSize));
        if(!IS_FUZZING && head.last(2) != head.sliced(blockSize - 2, 2))
        {
            continue;
        }
        open = [data, key, offset, head, packed, blockSize, isSigned]
        {
            const quint64 size = data->GetSize() - offset;
            NSourcePtr source;
            if(isSigned)
            {
                source = OpenFeedback(std::make_unique<NFileSource>(data, offset, size), key, QByteArray());
                source->Skip(static_cast<quint64>(head.size()));
                source = std::make_unique<NHashedSource>(std::move(source), head);
            }
            else
            {
                // The cipher starts again behind the head.
                source = OpenFeedback(std::make_unique<NFileSource>(data, static_cast<quint64>(head.size()), size - static_cast<quint64>(head.size())), key, packed.last(blockSize));
            }
            return source;
        };
    }
    if(!open && this->keys.empty() && !this->problem.isEmpty())
    {
        ThrowUnsupported(this->problem);
    }
    if(!open)
    {
        throw NArchiveError(NArchiveErrorKind::WRONG_PASSWORD);
    }
    return open;
}

std::function<NSourcePtr()> NPgpCipher::OpenSealed(const NFileReaderPtr& data, const NPgpKind kind, const NKey& key)
{
    constexpr quint64 SHORT_HEAD = 4; // version, cipher, mode, size of the chunks
    constexpr quint64 SALT_SIZE = 32;
    constexpr quint8 MAX_CHUNK_BITS = 20;
    constexpr int CHUNK_SHIFT = 6;
    constexpr quint64 SIGNATURE_SIZE = NOcb::SIGNATURE_SIZE;
    const bool isNew = kind == NPgpKind::SIGNED_ENCRYPTED;
    const QByteArray head = data->ReadBlock(0, SHORT_HEAD);
    const quint8 method = static_cast<quint8>(head[1]);
    const quint8 chunkBits = static_cast<quint8>(head[3]);
    if(static_cast<quint8>(head[2]) != OCB)
    {
        ThrowUnsupported(QStringLiteral("OpenPGP EAX/GCM"));
    }
    const qsizetype keySize = GetKeySize(method);
    if(keySize == 0)
    {
        ThrowUnsupported(GetName(method));
    }
    if(chunkBits > MAX_CHUNK_BITS)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    if(key.bytes.size() != keySize && !isNew)
    {
        return {};
    }
    const quint64 chunkSize = 1ULL << (chunkBits + CHUNK_SHIFT);
    const QByteArray extra = static_cast<char>(HEAD_BITS | static_cast<quint8>(kind)) + head;
    QByteArray cipherKey = key.bytes;
    QByteArray nonce;
    quint64 start = SHORT_HEAD;
    if(isNew)
    {
        constexpr qsizetype NONCE_START = NOcb::NONCE_SIZE - static_cast<qsizetype>(sizeof(quint64));
        const QByteArray made = Derive(key.bytes, data->ReadBlock(start, SALT_SIZE), extra, keySize + NONCE_START);
        cipherKey = made.first(keySize);
        nonce = made.sliced(keySize) + QByteArray(sizeof(quint64), '\0');
        start += SALT_SIZE;
    }
    else
    {
        nonce = data->ReadBlock(start, static_cast<quint64>(NOcb::NONCE_SIZE));
        start += static_cast<quint64>(NOcb::NONCE_SIZE);
    }
    if(data->GetSize() < start + SIGNATURE_SIZE)
    {
        ThrowDamaged();
    }
    const quint64 size = data->GetSize() - start - SIGNATURE_SIZE; // without the signature of the whole
    const quint64 count = (size + chunkSize + SIGNATURE_SIZE - 1) / (chunkSize + SIGNATURE_SIZE);
    const auto cipher = std::make_shared<NOcb>(cipherKey);
    const auto read = [data, cipher, nonce, extra, isNew, start, size, chunkSize, count](const quint64 index)
    {
        // The number of the chunk is a part of the nonce, and is signed in old files.
        std::array<char, sizeof(quint64)> number;
        qToBigEndian(index, number.data());
        QByteArray chunkNonce = nonce;
        for(size_t place = 0; place < number.size(); place++)
        {
            chunkNonce[chunkNonce.size() - static_cast<qsizetype>(number.size() - place)] ^= number[place];
        }
        QByteArray chunkExtra = isNew ? extra : extra + QByteArray(number.data(), number.size());
        const quint64 offset = index * (chunkSize + SIGNATURE_SIZE);
        quint64 packedSize = std::min(chunkSize + SIGNATURE_SIZE, size - std::min(size, offset));
        if(index == count)
        {
            std::array<char, sizeof(quint64)> total;
            qToBigEndian(size - count * SIGNATURE_SIZE, total.data());
            chunkExtra += QByteArray(total.data(), total.size());
            packedSize = SIGNATURE_SIZE;
        }
        const std::optional<QByteArray> plain = cipher->Decrypt(data->ReadBlock(start + std::min(offset, size), packedSize), chunkNonce, chunkExtra);
        if(!plain && !IS_FUZZING)
        {
            throw NArchiveError(NArchiveErrorKind::CHECKSUM);
        }
        return plain.value_or(QByteArray(static_cast<qsizetype>(packedSize), '\0'));
    };
    try
    {
        static_cast<void>(read(0));
    }
    catch(const NArchiveError& error)
    {
        if(error.GetKind() == NArchiveErrorKind::CHECKSUM && isNew)
        {
            return {}; // the wrong key
        }
        throw;
    }
    return [read, count, chunkSize]
    {
        NSourcePtr source = std::make_unique<NBlockSource>(count + 1, chunkSize, [read, count](const quint64 index)
                                                           {
                                                               const QByteArray plain = read(index);
                                                               const NBlockSource::NBlock block(plain.begin(), index == count ? plain.begin() : plain.end()); // The last one is only a signature.
                                                               return block;
                                                           });
        return source;
    };
}

}
