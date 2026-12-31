#include "NFuzzInput.h"
#include "NZstdDecoder.h"

using namespace NoAdZip;

// A .zst file
extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    NFuzzInput input(data, size);
    NFuzzInput::Drain([&]() -> NSourcePtr
                      {
                          return std::make_unique<NZstdDecoder>(input.MakeInput());
                      });
    return 0;
}
