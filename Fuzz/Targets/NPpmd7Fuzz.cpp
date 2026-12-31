#include "NFuzzInput.h"
#include "NPpmd7Decoder.h"

using namespace NoAdZip;

// First byte: the order. PPMd as in a 7z file
extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    NFuzzInput input(data, size);
    constexpr quint32 ORDER_COUNT = 63;
    constexpr quint32 MEMORY_SIZE = 64 * 1024; // little, so that the model often runs out of it
    constexpr quint64 UNPACKED_SIZE = 256 * 1024;
    const quint32 order = NPpmd7Model::MIN_ORDER + input.TakeByte() % ORDER_COUNT;
    NFuzzInput::Drain([&]() -> NSourcePtr
                      {
                          return std::make_unique<NPpmd7Decoder>(input.MakeInput(), order, MEMORY_SIZE, UNPACKED_SIZE);
                      });
    return 0;
}
