#include "NBzip2Decoder.h"
#include "NFuzzInput.h"

using namespace NoAdZip;

// First byte: the variant
extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    NFuzzInput input(data, size);
    constexpr quint8 KIND_COUNT = 3;
    const auto kind = static_cast<NBzip2Kind>(input.TakeByte() % KIND_COUNT);
    NFuzzInput::Drain([&]() -> NSourcePtr
                      {
                          return std::make_unique<NBzip2Decoder>(input.MakeInput(), kind);
                      });
    return 0;
}
