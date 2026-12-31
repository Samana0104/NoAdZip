#pragma once

namespace NoAdZip
{

// True only in the builds of the fuzzers (preset linux-fuzz). There, formats ignore the checksums of headers, because made-up data
// almost never has the right one, and the fuzzers would not get past the header. The name of the macro is a convention of libFuzzer.
#ifdef FUZZING_BUILD_MODE_UNSAFE_FOR_PRODUCTION
inline constexpr bool IS_FUZZING = true;
#else
inline constexpr bool IS_FUZZING = false;
#endif

}
