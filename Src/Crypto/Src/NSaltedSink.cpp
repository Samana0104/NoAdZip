#include "NSaltedSink.h"

#include <QRandomGenerator>

#include "NAes.h"
#include "NKeyMaker.h"
#include "NSaltedSource.h"

namespace NoAdZip
{

namespace
{

void WriteArray(NByteSink& sink, const QByteArray& data)
{
    sink.Write(reinterpret_cast<const quint8*>(data.constData()), static_cast<size_t>(data.size()));
}

}

NSaltedSink::NSaltedSink(NByteSink& sink, const QByteArray& password)
    : NSaltedSink(sink, MakeKeys(password))
{
}

NSaltedSink::NSaltedSink(NByteSink& sink, const NKeys& keys)
    : sink(sink)
    , stream(std::make_unique<NAes>(keys.bytes.first(KEY_SIZE)), NCounterStream::NCounterKind::LITTLE_ENDIAN_FROM_ONE)
    , mac(QCryptographicHash::Sha1, keys.bytes.sliced(KEY_SIZE, KEY_SIZE))
{
    WriteArray(sink, keys.salt);
    WriteArray(sink, keys.bytes.last(NSaltedSource::CHECK_SIZE));
}

NSaltedSink::NKeys NSaltedSink::MakeKeys(const QByteArray& password)
{
    NKeys keys;
    std::array<quint32, SALT_SIZE / sizeof(quint32)> salt;
    QRandomGenerator::system()->fillRange(salt.data(), static_cast<qsizetype>(salt.size()));
    keys.salt = QByteArray(reinterpret_cast<const char*>(salt.data()), SALT_SIZE);
    keys.bytes = NKeyMaker::MakePbkdf2(QCryptographicHash::Sha1, password, keys.salt, NSaltedSource::ROUNDS, 2 * KEY_SIZE + NSaltedSource::CHECK_SIZE);
    return keys;
}

void NSaltedSink::Write(const quint8* data, size_t size)
{
    this->buffer.assign(data, data + size);
    this->stream.Apply(this->buffer.data(), size);
    this->mac.addData(QByteArrayView(this->buffer.data(), static_cast<qsizetype>(size)));
    this->sink.Write(this->buffer);
}

void NSaltedSink::Finish()
{
    WriteArray(this->sink, this->mac.result().first(NSaltedSource::MAC_SIZE));
}

}
