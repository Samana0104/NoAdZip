#pragma once

#include <QByteArray>

namespace NoAdZip
{

// Takes a stream of bytes from start to end. Encoders write to it. May throw NArchiveError.
class NByteSink
{
public:
    NByteSink() = default;
    virtual ~NByteSink() = default;
    NByteSink(const NByteSink&) = delete;
    NByteSink& operator=(const NByteSink&) = delete;

    virtual void Write(const quint8* data, size_t size) = 0;

    void Write(std::span<const quint8> data)
    {
        Write(data.data(), data.size());
    }

    void Write(const QByteArray& data)
    {
        Write(reinterpret_cast<const quint8*>(data.constData()), static_cast<size_t>(data.size()));
    }
};

}
