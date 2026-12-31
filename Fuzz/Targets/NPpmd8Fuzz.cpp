#include "NFuzzInput.h"
#include "NPpmd8Decoder.h"

using namespace NoAdZip;

// PPMd as in a zip file. The data starts with the settings: 4 bits for the order, 8 for the memory, 4 for the method.
extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    constexpr quint64 UNPACKED_SIZE = 64 * 1024;
    constexpr size_t SETTINGS_SIZE = 2;
    if(size < SETTINGS_SIZE)
    {
        return 0;
    }
    // Always 1 MiB, because more memory makes each run slow and finds nothing new.
    std::vector<quint8> packed(data, data + size);
    packed[0] &= 0x0F;
    packed[1] &= 0xF0;
    const NFuzzInput input(packed.data(), packed.size());
    NFuzzInput::Drain([&]() -> NSourcePtr
                      {
                          return std::make_unique<NPpmd8Decoder>(input.MakeInput(), UNPACKED_SIZE);
                      });
    return 0;
}
