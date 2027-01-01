#pragma once

#include "NByteSource.h"

namespace NoAdZip
{

// Data in large parts that can be unpacked without the parts before them. While the reader uses one part, other threads
// already unpack it and the next ones, if the processor has nothing else to do. NBlockSource is the same for small blocks.
// The data comes in small buffers that are used again, so the reader does not wait for a whole part.
class NPartSource final : public NByteSource
{
public:
    // Opens the part with this number on any thread. May throw NArchiveError, like the source that it returns.
    // The reader gets errors after the data before them.
    using NOpen = std::function<NSourcePtr(quint64 index)>;

    // partSize: the size of an unpacked part or more, which limits how many are kept in memory.
    NPartSource(quint64 partCount, quint64 partSize, NOpen open);
    // Waits for the other threads.
    ~NPartSource() override;

    [[nodiscard]] size_t Read(quint8* out, size_t size) override;
    [[nodiscard]] bool IsReady() const override;

private:
    struct NBuffer
    {
        std::unique_ptr<quint8[]> data;
        size_t size = 0;
    };
    struct NPart
    {
        quint64 index = 0;
        // Protected by the mutex of the state
        std::deque<NBuffer> buffers; // not used yet
        bool isTaken = false;        // by the thread that unpacks the part
        bool isDone = false;         // no other thread works on it anymore
        std::exception_ptr error;
    };
    // Used by all threads
    struct NState
    {
        // Runs on another thread.
        void Unpack(NPart& part);

        NOpen open;
        std::mutex mutex;
        std::condition_variable changed; // for the reader
        // Protected by mutex
        std::vector<NBuffer> freeBuffers;
        bool isStopping = false;
    };

    void StartParts();
    // Gets the next data of the first part, or opens it on this thread. Drops the part at its end.
    void Advance();

    quint64 partCount;
    size_t maxAhead;
    quint64 nextIndex = 0;
    std::shared_ptr<NState> state;
    std::deque<std::shared_ptr<NPart>> parts; // that were started and are not finished
    NSourcePtr source;                        // the first part, if this thread unpacks it
    NBuffer current;
    size_t position = 0; // in current
};

}
