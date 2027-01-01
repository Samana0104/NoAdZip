#pragma once

#include "NByteSink.h"

namespace NoAdZip
{

// Passes data on, and shows it to a function first, for example to add it to a checksum.
class NWatchSink final : public NByteSink
{
public:
    using NLook = std::function<void(std::span<const quint8> data)>;

    NWatchSink(NByteSink& sink, NLook look)
        : sink(sink)
        , look(std::move(look))
    {
    }

    using NByteSink::Write;
    void Write(const quint8* data, size_t size) override
    {
        this->look(std::span(data, size));
        this->sink.Write(data, size);
    }

private:
    NByteSink& sink;
    NLook look;
};

}
