#pragma once

#include "NByteSource.h"

namespace NoAdZip
{

// Runs another source on its own thread, so that unpacking goes on while the reader writes the data to the disk.
// Without a free processor it just passes the calls on.
class NAheadSource final : public NByteSource
{
public:
    // Returns source itself if this would not help. size: of the data, if it is known
    [[nodiscard]] static NSourcePtr Wrap(NSourcePtr source, std::optional<quint64> size);

    explicit NAheadSource(NSourcePtr source);
    // Waits for the other thread.
    ~NAheadSource() override;

    [[nodiscard]] size_t Read(quint8* out, size_t size) override;
    void Skip(quint64 size) override;
    [[nodiscard]] bool IsReady() const override;

private:
    static constexpr size_t BUFFER_COUNT = 8;

    struct NBuffer
    {
        std::unique_ptr<quint8[]> data;
        size_t size = 0;
    };
    // Used by both threads
    struct NState
    {
        // Runs on the other thread.
        void Run();
        [[nodiscard]] size_t Fill(NBuffer& buffer);

        NSourcePtr source;
        std::array<NBuffer, BUFFER_COUNT> buffers;
        std::mutex mutex;
        std::condition_variable changed;
        // Protected by mutex. Buffer n is at index n % BUFFER_COUNT.
        size_t filledCount = 0;
        size_t usedCount = 0;
        bool isTaken = false; // by the thread that reads the source from now on
        bool isStopping = false;
        bool isDone = false; // the other thread has stopped
        std::exception_ptr error;
    };

    // Makes sure that there is unread data in the current buffer. Returns false at the end.
    [[nodiscard]] bool Prepare();
    // Decides at the first use which thread reads the source.
    void Start();

    std::shared_ptr<NState> state;
    bool isStarted = false;
    bool isDirect = false;   // no other thread
    bool hasCurrent = false; // the buffer at usedCount is in use
    size_t position = 0;     // in the current buffer
};

}
