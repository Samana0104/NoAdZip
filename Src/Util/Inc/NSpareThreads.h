#pragma once

namespace NoAdZip
{

// Shares the processor between threads that must run and helpers that only make things faster.
class NSpareThreads final
{
public:
    // Marks the current thread as working while it exists.
    class NBusy final
    {
    public:
        NBusy();
        ~NBusy();
        NBusy(const NBusy&) = delete;
        NBusy& operator=(const NBusy&) = delete;
    };

    NSpareThreads() = delete;

    // Runs work on another thread if fewer threads are working than the processor has. Otherwise returns false.
    // The work can start late, so do not wait for it unless it has started.
    [[nodiscard]] static bool TryStart(std::function<void()> work);
    [[nodiscard]] static size_t GetMaxCount();

private:
    static inline std::atomic<size_t> busyCount = 0;
};

}
