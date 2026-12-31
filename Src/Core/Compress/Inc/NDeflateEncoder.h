#pragma once

#include <QByteArray>

#include "NBlockEncoder.h"
#include "NLsbBitWriter.h"
#include "NPackLevel.h"

namespace NoAdZip
{

// Deflate (RFC 1951)
class NDeflateEncoder final : public NBlockEncoder
{
public:
    explicit NDeflateEncoder(NPackLevel level);

    static constexpr size_t BLOCK_SIZE = 1024 * 1024;

    [[nodiscard]] size_t GetBlockSize() const override;
    [[nodiscard]] size_t GetHistorySize() const override;
    [[nodiscard]] NOrderedPool::NStep Encode(std::span<const quint8> data, size_t historySize, bool isLast, NByteSink& sink) override;

    // Compresses in one go. A block that is not the last one ends at a whole byte, so that others can follow.
    [[nodiscard]] static std::vector<quint8> Pack(std::span<const quint8> data, size_t historySize, bool isLast, NPackLevel level);

private:
    NPackLevel level;
};

// Deflate with the header and the checksum of gzip (RFC 1952)
class NGzipEncoder final : public NBlockEncoder
{
public:
    // modified: seconds since 1970, or 0
    NGzipEncoder(NPackLevel level, QByteArray fileName, quint32 modified);

    [[nodiscard]] size_t GetBlockSize() const override;
    [[nodiscard]] size_t GetHistorySize() const override;
    void Begin(NByteSink& sink) override;
    void AddOriginal(std::span<const quint8> data) override;
    void Finish(NByteSink& sink) override;
    [[nodiscard]] NOrderedPool::NStep Encode(std::span<const quint8> data, size_t historySize, bool isLast, NByteSink& sink) override;

private:
    NDeflateEncoder deflate;
    QByteArray fileName;
    quint32 modified;
    quint32 crc = 0;
    quint32 size = 0; // the lowest 32 bits
};

}
