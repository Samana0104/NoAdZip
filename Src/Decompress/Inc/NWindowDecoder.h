#pragma once

#include "NArchiveError.h"
#include "NByteSource.h"

namespace NoAdZip
{

// Base of the decoders. It keeps the output that later data can refer back to (the window)
// and hands the output to the reader.
//
// The window is a flat buffer: when it is full, the last historySize bytes move to the front. It starts small and grows
// only while data arrives, so a damaged header that asks for a huge window does not reserve memory.
class NWindowDecoder : public NByteSource
{
public:
    [[nodiscard]] size_t Read(quint8* out, size_t size) final;

protected:
    // historySize: how far back a match can reach. maxStep: the most bytes that one step of Decode writes.
    NWindowDecoder(quint64 historySize, size_t maxStep);

    // The window moves by multiples of this, so the lowest bits of writePos follow the position in the data.
    static constexpr size_t MOVE_ALIGNMENT = 16;

    // Writes at window + writePos and moves writePos, until writePos >= writeLimit or isFinished is set.
    // Checking writeLimit before each step is enough: there is room for maxStep more bytes and for the extra bytes
    // that CopyMatch writes.
    virtual void Decode() = 0;

    // Forgets the window and changes its size, for formats that start over in the middle of a stream.
    // Call this only when the reader has taken all output.
    void ResetWindow(quint64 newHistorySize, size_t newMaxStep);

    // Repeats length bytes from distance bytes back.
    inline void CopyMatch(size_t distance, size_t length)
    {
        if(distance > this->writePos || distance == 0) [[unlikely]]
        {
            ThrowDamaged();
        }
        CopyMatchTo(this->window + this->writePos, distance, length);
        this->writePos += length;
    }

    // The same for old formats whose window starts with zeros, so a match can reach back before the first byte.
    void CopyMatchOrZeros(size_t distance, size_t length);

    // The same for decoder loops that keep the position in a local variable. The caller checks the distance.
    // May write up to COPY_SLACK bytes too many.
    static inline void CopyMatchTo(quint8* out, size_t distance, size_t length)
    {
        const quint8* from = out - distance;
        if(distance >= sizeof(NCopyBlock)) [[likely]]
        {
            const quint8* outEnd = out + length;
            do
            {
                NCopyBlock block;
                std::memcpy(&block, from, sizeof(block));
                std::memcpy(out, &block, sizeof(block));
                from += sizeof(block);
                out += sizeof(block);
            } while(out < outEnd);
        }
        else if(distance == 1)
        {
            std::memset(out, *from, length);
        }
        else
        {
            for(size_t index = 0; index < length; index++)
            {
                out[index] = from[index];
            }
        }
    }

    quint8* window = nullptr;
    size_t writePos = 0;
    size_t writeLimit = 0;
    bool isFinished = false;

private:
    using NCopyBlock = std::array<quint8, 16>;
    static constexpr size_t COPY_SLACK = sizeof(NCopyBlock);

    void MakeRoom();
    void Allocate(size_t newCapacity);

    std::unique_ptr<quint8[]> buffer;
    size_t capacity = 0;    // where writeLimit is when the buffer is used up
    size_t maxCapacity = 0; // the buffer does not grow past this
    size_t historySize = 0;
    size_t maxStep = 0;
    size_t readPos = 0;
};

}
