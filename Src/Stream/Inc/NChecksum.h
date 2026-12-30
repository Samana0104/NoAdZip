#pragma once

#include <QByteArray>
#include <QCryptographicHash>

namespace NoAdZip
{

// Checksums other than CRC-32, for NChecksumSource
class NChecksum
{
public:
    NChecksum() = default;
    virtual ~NChecksum() = default;
    NChecksum(const NChecksum&) = delete;
    NChecksum& operator=(const NChecksum&) = delete;

    virtual void Update(const quint8* data, size_t size) = 0;
    [[nodiscard]] virtual bool IsMatch() const = 0;
};

// CRC-16 with the polynomial of LZH and ARC
class NCrc16Checksum final : public NChecksum
{
public:
    explicit NCrc16Checksum(quint16 expected);

    void Update(const quint8* data, size_t size) override;
    [[nodiscard]] bool IsMatch() const override;
    [[nodiscard]] static quint16 Calculate(quint16 crc, const quint8* data, size_t size);

private:
    quint16 expected;
    quint16 crc = 0;
};

// SHA-1, MD5 and the others that Qt has
class NHashChecksum final : public NChecksum
{
public:
    NHashChecksum(QCryptographicHash::Algorithm algorithm, QByteArray expected);

    void Update(const quint8* data, size_t size) override;
    [[nodiscard]] bool IsMatch() const override;

private:
    QCryptographicHash hash;
    QByteArray expected;
};

}
