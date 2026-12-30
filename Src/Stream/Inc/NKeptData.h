#pragma once

#include "NByteSource.h"

namespace NoAdZip
{

// Unpacked data that stays in memory, so that it does not have to be unpacked again.
// It grows while data arrives, and gives up if there is too much of it.
class NKeptData final
{
public:
    NKeptData();
    NKeptData(const NKeptData&) = delete;
    NKeptData& operator=(const NKeptData&) = delete;

    // Memory to write to, at least one byte. Empty if there is too much data.
    [[nodiscard]] std::span<quint8> GetRoom();
    void Advance(size_t size);
    // False if the data was too much.
    [[nodiscard]] bool IsComplete() const;
    [[nodiscard]] quint64 GetSize() const;
    // The data from offset to the end of its chunk
    [[nodiscard]] std::span<const quint8> GetPart(quint64 offset) const;

private:
    std::vector<std::unique_ptr<quint8[]>> chunks;
    quint64 size = 0;
    quint64 maxSize;
    bool isDropped = false;
};

using NKeptDataPtr = std::shared_ptr<NKeptData>;

// Keeps everything that passes through.
class NKeepingSource final : public NByteSource
{
public:
    NKeepingSource(NSourcePtr source, NKeptDataPtr data);

    [[nodiscard]] size_t Read(quint8* out, size_t size) override;
    void Skip(quint64 size) override;

private:
    NSourcePtr source;
    NKeptDataPtr data;
};

// Reads a part of data that was kept.
class NKeptSource final : public NByteSource
{
public:
    // The part must be inside the data.
    NKeptSource(std::shared_ptr<const NKeptData> data, quint64 offset, quint64 size);

    [[nodiscard]] size_t Read(quint8* out, size_t size) override;
    void Skip(quint64 size) override;
    [[nodiscard]] bool IsReady() const override;

private:
    std::shared_ptr<const NKeptData> data;
    quint64 offset;
    quint64 leftSize;
};

}
