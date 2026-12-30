#include "NSaltedSource.h"

#include "NAes.h"
#include "NArchiveError.h"
#include "NCounterSource.h"
#include "NKeyMaker.h"
#include "NLea.h"

namespace NoAdZip
{

// Passes the encrypted data on, and checks it at the end.
class NSaltedSource::NMacSource final : public NByteSource
{
public:
    NMacSource(NSourcePtr source, quint64 size, const QByteArray& key, QByteArray expected)
        : source(std::move(source))
        , leftSize(size)
        , mac(QCryptographicHash::Sha1, key)
        , expected(std::move(expected))
    {
    }

    [[nodiscard]] size_t Read(quint8* out, size_t size) override
    {
        const size_t count = this->source->Read(out, static_cast<size_t>(std::min<quint64>(size, this->leftSize)));
        this->mac.addData(QByteArrayView(out, static_cast<qsizetype>(count)));
        this->leftSize -= count;
        if(count > 0 && this->leftSize == 0 && this->mac.result().first(MAC_SIZE) != this->expected)
        {
            throw NArchiveError(NArchiveErrorKind::CHECKSUM);
        }
        return count;
    }

private:
    NSourcePtr source;
    quint64 leftSize;
    QMessageAuthenticationCode mac;
    QByteArray expected;
};

NSaltedSource::NSaltedSource(NSourcePtr source, quint64 size, const QByteArray& password, const NSettings& settings)
{
    const QByteArray keys = NKeyMaker::MakePbkdf2(QCryptographicHash::Sha1, password, settings.salt, ROUNDS, 2 * settings.keySize + CHECK_SIZE);
    if(keys.last(CHECK_SIZE) != settings.check)
    {
        throw NArchiveError(NArchiveErrorKind::WRONG_PASSWORD);
    }
    const QByteArray key = keys.first(settings.keySize);
    std::unique_ptr<NBlockCipher> cipher;
    NCounterStream::NCounterKind counter = NCounterStream::NCounterKind::LITTLE_ENDIAN_FROM_ONE;
    if(settings.kind == NCipherKind::AES)
    {
        cipher = std::make_unique<NAes>(key);
    }
    else
    {
        cipher = std::make_unique<NLea>(key);
        counter = NCounterStream::NCounterKind::BIG_ENDIAN_FROM_ZERO;
    }
    auto checked = std::make_unique<NMacSource>(std::move(source), size, keys.sliced(settings.keySize, settings.keySize), settings.mac);
    this->source = std::make_unique<NCounterSource>(std::move(checked), std::move(cipher), counter);
}

size_t NSaltedSource::Read(quint8* out, size_t size)
{
    const size_t count = this->source->Read(out, size);
    return count;
}

}
