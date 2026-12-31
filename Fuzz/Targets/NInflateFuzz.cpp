#include "NFuzzInput.h"
#include "NInflateDecoder.h"

using namespace NoAdZip;

// First byte: the variant
extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    NFuzzInput input(data, size);
    constexpr quint8 KIND_COUNT = 3;
    const auto kind = static_cast<NInflateKind>(input.TakeByte() % KIND_COUNT);
    NFuzzInput::Drain([&]() -> NSourcePtr
                      {
                          return std::make_unique<NInflateDecoder>(input.MakeInput(), kind);
                      });
    return 0;
}
