#pragma once

#include "NByteSink.h"

namespace NoAdZip
{

// Keeps the data in memory.
class NVectorSink final : public NByteSink
{
public:
    using NByteSink::Write;

    void Write(const quint8* data, size_t size) override
    {
        this->bytes.insert(this->bytes.end(), data, data + size);
    }

    [[nodiscard]] std::vector<quint8>& GetBytes()
    {
        return this->bytes;
    }

private:
    std::vector<quint8> bytes;
};

}
