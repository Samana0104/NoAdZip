#pragma once

#include "NByteSink.h"

namespace NoAdZip
{

// Counts and passes on.
class NCountingSink final : public NByteSink
{
public:
    explicit NCountingSink(NByteSink& sink)
        : sink(sink)
    {
    }

    using NByteSink::Write;
    void Write(const quint8* data, size_t size) override
    {
        this->sink.Write(data, size);
        this->count += size;
    }

    [[nodiscard]] quint64 GetCount() const
    {
        return this->count;
    }

private:
    NByteSink& sink;
    quint64 count = 0;
};

}
