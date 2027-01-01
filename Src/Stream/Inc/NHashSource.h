#pragma once

#include <QCryptographicHash>

#include "NByteSource.h"

namespace NoAdZip
{

// Passes data on, and adds it to a hash. The hash has to live as long as this.
class NHashSource final : public NByteSource
{
public:
    NHashSource(NSourcePtr source, QCryptographicHash& hash)
        : source(std::move(source))
        , hash(hash)
    {
    }

    [[nodiscard]] size_t Read(quint8* out, size_t size) override
    {
        const size_t count = this->source->Read(out, size);
        this->hash.addData(QByteArrayView(out, static_cast<qsizetype>(count)));
        return count;
    }

private:
    NSourcePtr source;
    QCryptographicHash& hash;
};

}
