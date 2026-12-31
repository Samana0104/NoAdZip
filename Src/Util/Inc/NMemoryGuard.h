#pragma once

#if defined(__SANITIZE_ADDRESS__)
#define NOADZIP_HAS_ASAN 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define NOADZIP_HAS_ASAN 1
#endif
#endif

#ifdef NOADZIP_HAS_ASAN
#include <sanitizer/asan_interface.h>
#endif

namespace NoAdZip
{

// Marks parts of a buffer that nobody may touch, so that ASan also finds errors inside of the buffer.
// Does nothing in builds without ASan.
class NMemoryGuard final
{
public:
    NMemoryGuard() = delete;

    static inline void Forbid([[maybe_unused]] const void* data, [[maybe_unused]] size_t size)
    {
#ifdef NOADZIP_HAS_ASAN
        ASAN_POISON_MEMORY_REGION(data, size);
#endif
    }

    static inline void Allow([[maybe_unused]] const void* data, [[maybe_unused]] size_t size)
    {
#ifdef NOADZIP_HAS_ASAN
        ASAN_UNPOISON_MEMORY_REGION(data, size);
#endif
    }

    // Stops the program if a decoder broke its own rules, even if that did no harm this time.
    static inline void Require([[maybe_unused]] bool isTrue)
    {
#ifdef NOADZIP_HAS_ASAN
        if(!isTrue)
        {
            std::abort();
        }
#endif
    }
};

}
