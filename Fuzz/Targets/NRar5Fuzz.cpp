#include "NArchiveError.h"
#include "NFuzzInput.h"
#include "NRar5Decoder.h"
#include "NRarFilterSource.h"

using namespace NoAdZip;

// Two files after each other, as in a solid archive. The first byte tells how much of the data belongs to the first one.
extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    constexpr quint64 WINDOW_SIZE = 256 * 1024;
    constexpr quint64 LONG_SIZE = 512 * 1024; // enough to move the window
    constexpr quint64 SHORT_SIZE = 64 * 1024; // much faster
    constexpr quint8 LONG_EVERY = 8;
    if(size == 0)
    {
        return 0;
    }
    const quint64 unpackedSize = data[0] % LONG_EVERY == 0 ? LONG_SIZE : SHORT_SIZE;
    const size_t firstSize = (size - 1) * data[0] / std::numeric_limits<quint8>::max();
    const std::array<NFuzzInput, 2> files{ NFuzzInput(data + 1, firstSize), NFuzzInput(data + 1 + firstSize, size - 1 - firstSize) };
    NRar5Decoder decoder(WINDOW_SIZE, false);
    try
    {
        for(const NFuzzInput& file : files)
        {
            decoder.StartFile(file.MakeInput(), file.GetLeft(), unpackedSize);
            NRarFilterSource source(decoder);
            NFuzzInput::Drain(source);
            decoder.FinishFile();
        }
    }
    catch(const NArchiveError&)
    {
        // The usual end for made-up data
    }
    return 0;
}
