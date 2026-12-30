#pragma once

#include "NByteSink.h"
#include "NOrderedPool.h"
#include "NPackMonitor.h"

namespace NoAdZip
{

// A compression method for a whole stream. The data is cut into blocks, which are compressed on several threads.
class NBlockEncoder
{
public:
    NBlockEncoder() = default;
    virtual ~NBlockEncoder() = default;
    NBlockEncoder(const NBlockEncoder&) = delete;
    NBlockEncoder& operator=(const NBlockEncoder&) = delete;

    [[nodiscard]] virtual size_t GetBlockSize() const = 0;
    // How much of the data before a block is passed along with it, for matches that reach back.
    [[nodiscard]] virtual size_t GetHistorySize() const
    {
        return 0;
    }
    // Memory needed to compress one block, for methods that need a lot. This limits the number of threads.
    [[nodiscard]] virtual quint64 GetBlockMemory() const
    {
        return 0;
    }

    // These run in order, on the thread that writes.
    virtual void Begin([[maybe_unused]] NByteSink& sink)
    {
    }
    // The original data, before it is compressed
    virtual void AddOriginal([[maybe_unused]] std::span<const quint8> data)
    {
    }
    virtual void Finish([[maybe_unused]] NByteSink& sink)
    {
    }

    // Call this before the first Encode. The monitor must live as long as the encoder is used.
    void SetMonitor(const NPackMonitor& newMonitor)
    {
        this->monitor = &newMonitor;
    }

    // Runs on several threads. Reports data to the monitor, without the history. data starts with historySize bytes of the previous blocks. Only the last block can be empty.
    // The returned step writes the result. data is valid until it has run.
    [[nodiscard]] virtual NOrderedPool::NStep Encode(std::span<const quint8> data, size_t historySize, bool isLast, NByteSink& sink) = 0;

protected:
    void Advance(size_t size) const
    {
        if(this->monitor)
        {
            this->monitor->Advance(size);
        }
    }

    const NPackMonitor* monitor = nullptr;
};

using NBlockEncoderPtr = std::unique_ptr<NBlockEncoder>;

}
