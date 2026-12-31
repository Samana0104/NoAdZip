#pragma once

#include <QByteArray>

namespace NoAdZip
{

// RC4, which old Office documents use. It is not safe any more, so this is only for reading.
class NRc4 final
{
public:
    explicit NRc4(const QByteArray& key);

    // Changes the bytes in place. Each call goes on where the last one stopped.
    void Apply(std::span<quint8> data);
    void Skip(size_t size);

private:
    [[nodiscard]] quint8 Next();

    std::array<quint8, 256> state{};
    quint8 first = 0;
    quint8 second = 0;
};

}
