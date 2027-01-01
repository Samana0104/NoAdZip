#pragma once

#include <QCryptographicHash>

#include "NByteSink.h"

namespace NoAdZip
{

// Passes data on, and adds it to a hash.
class NHashSink final : public NByteSink
{
public:
    NHashSink(NByteSink& sink, QCryptographicHash::Algorithm algorithm)
        : sink(sink)
        , hash(algorithm)
    {
    }

    using NByteSink::Write;
    void Write(const quint8* data, size_t size) override
    {
        this->hash.addData(QByteArrayView(data, static_cast<qsizetype>(size)));
        this->sink.Write(data, size);
    }

    [[nodiscard]] QByteArray GetHash() const
    {
        const QByteArray result = this->hash.result();
        return result;
    }

private:
    NByteSink& sink;
    QCryptographicHash hash;
};

}
