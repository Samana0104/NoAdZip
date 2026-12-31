#include "NFuzzInput.h"
#include "NLzma2Decoder.h"

using namespace NoAdZip;

// First byte: the size of the dictionary, as in a 7z file
extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    NFuzzInput input(data, size);
    constexpr quint8 PROPERTY_COUNT = 17; // up to 1 MiB
    const quint8 property = input.TakeByte() % PROPERTY_COUNT;
    NFuzzInput::Drain([&]() -> NSourcePtr
                      {
                          return std::make_unique<NLzma2Decoder>(input.MakeInput(), NLzma2Decoder::GetDictionarySize(property));
                      });
    return 0;
}
