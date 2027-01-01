#include "NZipCryptoSource.h"

#include "NArchiveError.h"

namespace NoAdZip
{

NZipCryptoSource::NZipCryptoSource(NSourcePtr source, const QByteArray& password, const QByteArray& header, quint8 checkByte)
    : source(std::move(source))
    , keys(password)
{
    std::array<quint8, HEADER_SIZE> bytes{};
    std::memcpy(bytes.data(), header.constData(), std::min(bytes.size(), static_cast<size_t>(header.size())));
    this->keys.Decrypt(bytes.data(), bytes.size());
    if(bytes.back() != checkByte)
    {
        throw NArchiveError(NArchiveErrorKind::WRONG_PASSWORD);
    }
}

size_t NZipCryptoSource::Read(quint8* out, size_t size)
{
    const size_t count = this->source->Read(out, size);
    this->keys.Decrypt(out, count);
    return count;
}

}
