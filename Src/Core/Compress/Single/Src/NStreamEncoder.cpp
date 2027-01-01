#include "NStreamEncoder.h"

#include "NBzip2Encoder.h"
#include "NDeflateEncoder.h"
#include "NLz4Encoder.h"
#include "NLzipEncoder.h"
#include "NLzmaFileEncoder.h"
#include "NLzwEncoder.h"
#include "NXzEncoder.h"
#include "NZstdEncoder.h"

namespace NoAdZip
{

namespace
{

class NStoreEncoder final : public NBlockEncoder
{
public:
    [[nodiscard]] size_t GetBlockSize() const override
    {
        return 1024 * 1024;
    }

    [[nodiscard]] NOrderedPool::NStep Encode(std::span<const quint8> data, [[maybe_unused]] size_t historySize, [[maybe_unused]] bool isLast, NByteSink& sink) override
    {
        Advance(data.size());
        return [data, &sink]
        {
            sink.Write(data);
        };
    }
};

}

QStringList NStreamEncoder::GetSuffixes()
{
    return { QStringLiteral("gz"), QStringLiteral("bz2"), QStringLiteral("xz"), QStringLiteral("zst"), QStringLiteral("lz4"), QStringLiteral("lz"), QStringLiteral("lzma"), QStringLiteral("z") };
}

NBlockEncoderPtr NStreamEncoder::Make(const QString& suffix, NPackLevel level)
{
    NBlockEncoderPtr encoder;
    if(suffix.isEmpty())
    {
        encoder = std::make_unique<NStoreEncoder>();
    }
    else if(suffix == QLatin1StringView("gz"))
    {
        encoder = std::make_unique<NGzipEncoder>(level, QByteArray(), 0);
    }
    else if(suffix == QLatin1StringView("bz2"))
    {
        encoder = std::make_unique<NBzip2Encoder>(level);
    }
    else if(suffix == QLatin1StringView("xz"))
    {
        encoder = std::make_unique<NXzEncoder>(level);
    }
    else if(suffix == QLatin1StringView("zst"))
    {
        encoder = std::make_unique<NZstdEncoder>(level);
    }
    else if(suffix == QLatin1StringView("lz4"))
    {
        encoder = std::make_unique<NLz4Encoder>(level);
    }
    else if(suffix == QLatin1StringView("lz"))
    {
        encoder = std::make_unique<NLzipEncoder>(level);
    }
    else if(suffix == QLatin1StringView("lzma"))
    {
        encoder = std::make_unique<NLzmaFileEncoder>(level);
    }
    else if(suffix == QLatin1StringView("z"))
    {
        encoder = std::make_unique<NLzwEncoder>(NLzwEncoder::COMPRESS_BITS, true);
    }
    return encoder;
}

}
