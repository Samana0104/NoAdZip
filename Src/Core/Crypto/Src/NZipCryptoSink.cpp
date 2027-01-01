#include "NZipCryptoSink.h"

#include <QRandomGenerator>

#include "NZipCryptoSource.h"

namespace NoAdZip
{

NZipCryptoSink::NZipCryptoSink(NByteSink& sink, const QByteArray& password)
    : sink(sink)
    , keys(password)
{
}

void NZipCryptoSink::Begin(quint8 checkByte)
{
    std::array<quint32, NZipCryptoSource::HEADER_SIZE / sizeof(quint32)> random;
    QRandomGenerator::system()->fillRange(random.data(), static_cast<qsizetype>(random.size()));
    std::array<quint8, NZipCryptoSource::HEADER_SIZE> header;
    std::memcpy(header.data(), random.data(), header.size());
    header.back() = checkByte;
    Write(header.data(), header.size());
}

void NZipCryptoSink::Write(const quint8* data, size_t size)
{
    this->buffer.assign(data, data + size);
    this->keys.Encrypt(this->buffer.data(), size);
    this->sink.Write(this->buffer);
}

}
