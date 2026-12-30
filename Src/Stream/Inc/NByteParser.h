#pragma once

#include <QByteArray>

namespace NoAdZip
{

// Reads numbers and byte strings from a header in memory. Reading past the end throws DAMAGED.
class NByteParser final
{
public:
    explicit NByteParser(QByteArray data);

    [[nodiscard]] quint8 ReadU8();
    [[nodiscard]] quint16 ReadLe16();
    [[nodiscard]] quint32 ReadLe32();
    [[nodiscard]] quint64 ReadLe64();
    [[nodiscard]] quint16 ReadBe16();
    [[nodiscard]] quint32 ReadBe32();
    [[nodiscard]] quint64 ReadBe64();
    [[nodiscard]] QByteArray ReadBytes(quint64 size);
    // Reads up to the next zero byte, and skips that byte.
    [[nodiscard]] QByteArray ReadCString();
    void Skip(quint64 size);
    void Seek(quint64 newPos);

    [[nodiscard]] quint64 GetPos() const;
    [[nodiscard]] quint64 GetLeft() const;

private:
    // Returns the current position and moves forward.
    const char* Take(quint64 size);

    QByteArray data;
    quint64 pos = 0;
};

}
