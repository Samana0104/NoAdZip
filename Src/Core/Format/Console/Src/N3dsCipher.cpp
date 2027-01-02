#include "N3dsCipher.h"

#include <QCryptographicHash>
#include <QtEndian>

#include "NAes.h"
#include "NArchiveError.h"
#include "NByteParser.h"
#include "NCipherView.h"

namespace NoAdZip
{

namespace
{

constexpr qsizetype KEY_SIZE = 16;
constexpr quint64 ID_SIZE = 8;
constexpr QLatin1StringView SET{ "3ds/" };
constexpr QLatin1StringView GENERATOR{ "generator" }; // a number that the console adds

// A number of 128 bits
struct NLongNumber
{
    quint64 high = 0;
    quint64 low = 0;

    explicit NLongNumber(const QByteArray& bytes)
        : high(qFromBigEndian<quint64>(bytes.constData()))
        , low(qFromBigEndian<quint64>(bytes.constData() + sizeof(quint64)))
    {
    }

    void Rotate(int count)
    {
        constexpr int HALF = 64;
        if(count >= HALF)
        {
            std::swap(this->high, this->low);
            count -= HALF;
        }
        if(count > 0)
        {
            const quint64 newHigh = this->high << count | this->low >> (HALF - count);
            this->low = this->low << count | this->high >> (HALF - count);
            this->high = newHigh;
        }
    }

    void Mix(const NLongNumber& other)
    {
        this->high ^= other.high;
        this->low ^= other.low;
    }

    void Add(const NLongNumber& other)
    {
        this->low += other.low;
        this->high += other.high + (this->low < other.low ? 1 : 0);
    }

    [[nodiscard]] QByteArray GetBytes() const
    {
        QByteArray bytes(KEY_SIZE, Qt::Uninitialized);
        qToBigEndian(this->high, bytes.data());
        qToBigEndian(this->low, bytes.data() + sizeof(quint64));
        return bytes;
    }
};

}

N3dsCipher::N3dsCipher(NFileReaderPtr file, const QByteArray& header)
    : file(std::move(file))
{
    constexpr quint64 PARTITION_START = 0x108;
    constexpr quint64 PROGRAM_START = 0x118;
    constexpr quint64 METHOD_START = 0x18B;
    constexpr quint64 FLAGS_START = 0x18F;
    constexpr quint8 HAS_FIXED_KEY = 1;
    constexpr quint8 HAS_SEED = 0x20;
    constexpr quint8 IS_SYSTEM = 0x10; // in the fifth byte of the number of a program
    NByteParser parser(header);
    const QByteArray keyY = parser.ReadBytes(KEY_SIZE);
    parser.Seek(PARTITION_START);
    this->partitionId = parser.ReadBytes(ID_SIZE);
    parser.Skip(2);
    this->version = parser.ReadLe16();
    parser.Seek(PROGRAM_START);
    const QByteArray programId = parser.ReadBytes(ID_SIZE);
    parser.Seek(METHOD_START);
    const quint8 method = parser.ReadU8();
    parser.Seek(FLAGS_START);
    const quint8 flags = parser.ReadU8();
    if(flags & HAS_FIXED_KEY)
    {
        const bool isSystem = (static_cast<quint8>(programId.at(4)) & IS_SYSTEM) != 0;
        this->oldKey = isSystem ? GetKey(*this->file, QStringLiteral("fixedSystem")) : QByteArray(KEY_SIZE, '\0');
        this->makeNewKey = [key = this->oldKey]
        {
            return key;
        };
        return;
    }
    static const QHash<quint8, QString> NAMES{ { 0x00, QStringLiteral("slot0x2CKeyX") }, { 0x01, QStringLiteral("slot0x25KeyX") }, { 0x0A, QStringLiteral("slot0x18KeyX") }, { 0x0B, QStringLiteral("slot0x1BKeyX") } };
    if(!NAMES.contains(method))
    {
        ThrowDamaged();
    }
    this->oldKey = Mix(*this->file, GetKey(*this->file, NAMES.value(0)), keyY);
    this->makeNewKey = [source = this->file, name = NAMES.value(method), keyY, programId, hasSeed = (flags & HAS_SEED) != 0]
    {
        QByteArray newKeyY = keyY;
        if(hasSeed)
        {
            QByteArray id = programId;
            std::ranges::reverse(id);
            const QByteArray seed = GetKey(*source, QStringLiteral("seed") + QString::fromLatin1(id.toHex()));
            newKeyY = QCryptographicHash::hash(keyY + seed, QCryptographicHash::Sha256).first(KEY_SIZE);
        }
        QByteArray key = Mix(*source, GetKey(*source, name), newKeyY);
        return key;
    };
}

NFileReaderPtr N3dsCipher::Open(NPart part, const NExtent& data, bool isNewKey) const
{
    constexpr quint16 OLD_VERSION = 1;
    NBlockCipher::NBlock counter{};
    if(this->version == OLD_VERSION)
    {
        std::ranges::copy(this->partitionId, counter.begin());
        qToBigEndian(static_cast<quint32>(data.offset), counter.data() + counter.size() - sizeof(quint32));
    }
    else
    {
        std::ranges::reverse_copy(this->partitionId, counter.begin());
        counter[ID_SIZE] = static_cast<quint8>(part);
    }
    NFileReaderPtr plain = NCipherView::OpenCounter(this->file, data, isNewKey ? this->makeNewKey() : this->oldKey, counter);
    return plain;
}

void N3dsCipher::CheckHash(const NFileReader& plain, quint64 size, const QByteArray& hash)
{
    if(QCryptographicHash::hash(plain.ReadBlock(0, size), QCryptographicHash::Sha256) != hash)
    {
        ThrowWrongKey(SET + QStringLiteral("slot0x2CKeyX"));
    }
}

QByteArray N3dsCipher::GetTitleKey(const NFileReader& file, const QByteArray& ticket)
{
    constexpr quint64 KEY_START = 0x7F;
    constexpr quint64 TITLE_START = 0x9C;
    constexpr quint64 COMMON_START = 0xB1;
    NByteParser parser(ticket);
    parser.Seek(KEY_START);
    const QByteArray packedKey = parser.ReadBytes(KEY_SIZE);
    parser.Seek(TITLE_START);
    const QByteArray title = parser.ReadBytes(ID_SIZE);
    parser.Seek(COMMON_START);
    const int number = parser.ReadU8();
    const QByteArray common = Mix(file, GetKey(file, QStringLiteral("slot0x3DKeyX")), GetKey(file, QStringLiteral("common%1").arg(number)));
    NBlockCipher::NBlock start{};
    std::ranges::copy(title, start.begin());
    std::array<NBlockCipher::NBlock, 1> block;
    std::ranges::copy(packedKey, block.front().begin());
    NAes(common).DecryptChain(block, start);
    return QByteArray(reinterpret_cast<const char*>(block.front().data()), KEY_SIZE);
}

NFileReaderPtr N3dsCipher::OpenContent(const NFileReaderPtr& file, const NExtent& data, const QByteArray& titleKey, quint16 number)
{
    NBlockCipher::NBlock start{};
    qToBigEndian(number, start.data());
    NFileReaderPtr plain = NCipherView::OpenChain(file, data, titleKey, start);
    return plain;
}

QByteArray N3dsCipher::GetKey(const NFileReader& file, const QString& name)
{
    QByteArray key = file.GetKeys(SET + name, KEY_SIZE).first();
    return key;
}

QByteArray N3dsCipher::Mix(const NFileReader& file, const QByteArray& keyX, const QByteArray& keyY)
{
    constexpr int FIRST_TURN = 2;
    constexpr int SECOND_TURN = 87;
    NLongNumber number(keyX);
    number.Rotate(FIRST_TURN);
    number.Mix(NLongNumber(keyY));
    number.Add(NLongNumber(GetKey(file, GENERATOR)));
    number.Rotate(SECOND_TURN);
    QByteArray key = number.GetBytes();
    return key;
}

}
