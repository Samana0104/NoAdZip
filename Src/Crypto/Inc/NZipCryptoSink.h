#pragma once

#include "NByteSink.h"
#include "NZipCryptoKeys.h"

namespace NoAdZip
{

// Encrypts with the old encryption of zip, for formats that have nothing better. NZipCryptoSource reads this.
class NZipCryptoSink final : public NByteSink
{
public:
    NZipCryptoSink(NByteSink& sink, const QByteArray& password);

    // Writes the random header. Call this before writing data.
    void Begin(quint8 checkByte);

    using NByteSink::Write;
    void Write(const quint8* data, size_t size) override;

private:
    NByteSink& sink;
    NZipCryptoKeys keys;
    std::vector<quint8> buffer;
};

}
