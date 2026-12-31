#include "NFuzzInput.h"
#include "NLzmaDecoder.h"

using namespace NoAdZip;

// First byte: the properties, as in a .lzma file
extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    NFuzzInput input(data, size);
    const quint8 props = input.TakeByte();
    constexpr quint32 DICTIONARY_SIZE = 64 * 1024;
    NFuzzInput::Drain([&]() -> NSourcePtr
                      {
                          return std::make_unique<NLzmaDecoder>(input.MakeInput(), NLzmaProps::FromByte(props), DICTIONARY_SIZE, std::nullopt);
                      });
    return 0;
}
