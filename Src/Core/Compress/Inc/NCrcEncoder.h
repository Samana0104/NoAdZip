#pragma once

#include "NBlockEncoder.h"
#include "NCrc32.h"

namespace NoAdZip
{

// Another method that also calculates the checksum
class NCrcEncoder final : public NBlockEncoder
{
public:
    NCrcEncoder(NBlockEncoderPtr inner, const NPackMonitor& monitor)
        : inner(std::move(inner))
    {
        this->inner->SetMonitor(monitor);
    }

    [[nodiscard]] size_t GetBlockSize() const override
    {
        const size_t size = this->inner->GetBlockSize();
        return size;
    }

    [[nodiscard]] size_t GetHistorySize() const override
    {
        const size_t size = this->inner->GetHistorySize();
        return size;
    }

    [[nodiscard]] quint64 GetBlockMemory() const override
    {
        const quint64 memory = this->inner->GetBlockMemory();
        return memory;
    }

    void Begin(NByteSink& sink) override
    {
        this->inner->Begin(sink);
    }

    void AddOriginal(std::span<const quint8> data) override
    {
        this->crc = NCrc32::Update(this->crc, data.data(), data.size());
        this->inner->AddOriginal(data);
    }

    void Finish(NByteSink& sink) override
    {
        this->inner->Finish(sink);
    }

    [[nodiscard]] NOrderedPool::NStep Encode(std::span<const quint8> data, size_t historySize, bool isLast, NByteSink& sink) override
    {
        NOrderedPool::NStep step = this->inner->Encode(data, historySize, isLast, sink);
        return step;
    }

    [[nodiscard]] quint32 GetCrc() const
    {
        return this->crc;
    }

private:
    NBlockEncoderPtr inner;
    quint32 crc = 0;
};

}
