#include "NKeyMaker.h"

#include <QMessageAuthenticationCode>
#include <QtEndian>

#include "NArchiveError.h"
#include "NHmacChain.h"
#include "NSha1.h"

namespace NoAdZip
{

namespace
{

constexpr unsigned MAX_ROUND_BITS = 24; // more would take minutes

QByteArray ToUtf16(const QString& text)
{
    QByteArray bytes(text.size() * static_cast<qsizetype>(sizeof(char16_t)), Qt::Uninitialized);
    qToLittleEndian<quint16>(text.utf16(), text.size(), bytes.data());
    return bytes;
}

void XorInto(QByteArray& bytes, const QByteArray& other)
{
    for(qsizetype index = 0; index < bytes.size(); index++)
    {
        bytes[index] = static_cast<char>(bytes.at(index) ^ other.at(index));
    }
}

}

QByteArray NKeyMaker::MakePbkdf2(QCryptographicHash::Algorithm algorithm, const QByteArray& password, const QByteArray& salt, int rounds, qsizetype size)
{
    QByteArray key;
    if(NHmacChain::Supports(algorithm))
    {
        const NHmacChain chain(algorithm, password);
        for(quint32 block = 1; key.size() < size; block++)
        {
            std::array<char, sizeof(quint32)> number;
            qToBigEndian<quint32>(block, number.data());
            QByteArray last = chain.Hash(salt + QByteArrayView(number));
            QByteArray sum = last;
            chain.Run(last, sum, rounds - 1);
            key += sum;
        }
        key.truncate(size);
        return key;
    }
    QMessageAuthenticationCode mac(algorithm, password);
    for(quint32 block = 1; key.size() < size; block++)
    {
        std::array<char, sizeof(quint32)> number;
        qToBigEndian<quint32>(block, number.data());
        mac.reset();
        mac.addData(salt);
        mac.addData(QByteArrayView(number));
        QByteArray last = mac.result();
        QByteArray sum = last;
        for(int round = 1; round < rounds; round++)
        {
            mac.reset();
            mac.addData(last);
            last = mac.result();
            XorInto(sum, last);
        }
        key += sum;
    }
    key.truncate(size);
    return key;
}

QByteArray NKeyMaker::Get(const QByteArray& id, const std::function<QByteArray()>& make)
{
    const std::scoped_lock lock(this->mutex);
    auto place = this->kept.constFind(id);
    if(place == this->kept.constEnd())
    {
        place = this->kept.insert(id, make());
    }
    return *place;
}

QByteArray NKeyMaker::Make7z(const QString& password, const QByteArray& salt, unsigned roundBits)
{
    constexpr unsigned NO_HASH = 0x3F; // the password itself is the key
    constexpr qsizetype KEY_SIZE = 32;
    const QByteArray start = salt + ToUtf16(password);
    if(roundBits == NO_HASH)
    {
        QByteArray key = start.left(KEY_SIZE);
        key.resize(KEY_SIZE, '\0');
        return key;
    }
    if(roundBits > MAX_ROUND_BITS)
    {
        ThrowUnsupported(QStringLiteral("7z AES 2^%1").arg(roundBits));
    }
    const QByteArray key = Get(QByteArrayLiteral("7z") + static_cast<char>(roundBits) + start, [&start, roundBits]
                               {
                                   // The hash of the password with a counter behind it, for each value of the counter
                                   constexpr quint64 ROUNDS_AT_ONCE = 1024;
                                   const quint64 rounds = quint64{ 1 } << roundBits;
                                   const qsizetype stepSize = start.size() + static_cast<qsizetype>(sizeof(quint64));
                                   const quint64 atOnce = std::min(rounds, ROUNDS_AT_ONCE);
                                   const QByteArray buffer = (start + QByteArray(sizeof(quint64), '\0')).repeated(static_cast<qsizetype>(atOnce));
                                   QByteArray data = buffer;
                                   QCryptographicHash hash(QCryptographicHash::Sha256);
                                   for(quint64 round = 0; round < rounds; round += atOnce)
                                   {
                                       for(quint64 index = 0; index < atOnce; index++)
                                       {
                                           qToLittleEndian<quint64>(round + index, data.data() + static_cast<qsizetype>(index) * stepSize + start.size());
                                       }
                                       hash.addData(data);
                                   }
                                   return hash.result();
                               });
    return key;
}

NKeyMaker::NRar3Keys NKeyMaker::MakeRar3(const QString& password, const QByteArray& salt)
{
    constexpr qsizetype KEY_SIZE = 16;
    const QByteArray start = ToUtf16(password) + salt;
    const QByteArray both = Get(QByteArrayLiteral("rar3") + start, [&start]
                                {
                                    constexpr quint32 ROUNDS = 0x40000;
                                    constexpr quint32 ROUNDS_PER_BYTE = ROUNDS / 16;
                                    QByteArray data = start;
                                    QByteArray startBlock;
                                    NSha1 hash;
                                    for(quint32 round = 0; round < ROUNDS; round++)
                                    {
                                        hash.UpdateLikeRar(data);
                                        const std::array<quint8, 3> number{ static_cast<quint8>(round), static_cast<quint8>(round >> 8), static_cast<quint8>(round >> 16) };
                                        hash.Update(number.data(), number.size());
                                        if(round % ROUNDS_PER_BYTE == 0)
                                        {
                                            startBlock += static_cast<char>(hash.GetHash().back());
                                        }
                                    }
                                    // The key is made of 32-bit numbers in the other byte order.
                                    const std::array<quint8, NSha1::HASH_SIZE> last = hash.GetHash();
                                    QByteArray key(KEY_SIZE, Qt::Uninitialized);
                                    for(qsizetype index = 0; index < KEY_SIZE; index++)
                                    {
                                        key[index] = static_cast<char>(last[static_cast<size_t>(index ^ 3)]);
                                    }
                                    return key + startBlock;
                                });
    return { both.first(KEY_SIZE), both.sliced(KEY_SIZE) };
}

NKeyMaker::NRar5Keys NKeyMaker::MakeRar5(const QString& password, const QByteArray& salt, unsigned roundBits)
{
    constexpr qsizetype HASH_SIZE = 32;
    constexpr qsizetype CHECK_SIZE = 8;
    if(roundBits > MAX_ROUND_BITS)
    {
        ThrowUnsupported(QStringLiteral("RAR AES 2^%1").arg(roundBits));
    }
    const QByteArray secret = password.toUtf8();
    const QByteArray all = Get(QByteArrayLiteral("rar5") + static_cast<char>(roundBits) + salt + secret, [&secret, &salt, roundBits]
                               {
                                   // PBKDF2, but it goes on after the key and takes two more values from later rounds.
                                   constexpr std::array<int, 3> EXTRA_ROUNDS{ 0, 16, 16 };
                                   const NHmacChain chain(QCryptographicHash::Sha256, secret);
                                   QByteArray last = chain.Hash(salt + QByteArrayLiteral("\x00\x00\x00\x01"));
                                   QByteArray sum = last;
                                   QByteArray values;
                                   int rounds = (1 << roundBits) - 1;
                                   for(const int extra : EXTRA_ROUNDS)
                                   {
                                       rounds += extra;
                                       chain.Run(last, sum, rounds);
                                       rounds = 0;
                                       values += sum;
                                   }
                                   return values;
                               });
    NRar5Keys keys{ all.first(HASH_SIZE), all.sliced(HASH_SIZE, HASH_SIZE), QByteArray(CHECK_SIZE, '\0') };
    for(qsizetype index = 0; index < HASH_SIZE; index++)
    {
        char& value = keys.check[index % CHECK_SIZE];
        value = static_cast<char>(value ^ all.at(2 * HASH_SIZE + index));
    }
    return keys;
}

}
