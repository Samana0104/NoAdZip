#include "NBrotliDecoder.h"
#include "NBrotliEncoder.h"
#include "NFuzzInput.h"
#include "NMemorySource.h"

using namespace NoAdZip;

// First byte: 0 unpacks the rest. Others pack it, and it has to come back the same.
extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    constexpr quint8 KIND_COUNT = 4;
    NFuzzInput input(data, size);
    const quint8 kind = input.TakeByte() % KIND_COUNT;
    if(kind == 0)
    {
        NFuzzInput::Drain([&]() -> NSourcePtr
                          {
                              return std::make_unique<NBrotliDecoder>(input.MakeInput());
                          });
        return 0;
    }
    const std::span<const quint8> plain(data + 1, size > 0 ? size - 1 : 0);
    const std::vector<quint8> packed = NBrotliEncoder::Pack(plain, static_cast<NPackLevel>(kind - 1));
    NBrotliDecoder decoder(MakeInput(std::make_unique<NMemorySource>(QByteArray(reinterpret_cast<const char*>(packed.data()), static_cast<qsizetype>(packed.size())))));
    std::vector<quint8> back(plain.size());
    decoder.ReadExact(back.data(), back.size());
    quint8 more = 0;
    if(!std::ranges::equal(back, plain) || decoder.Read(&more, 1) != 0)
    {
        qFatal("The data has changed");
    }
    return 0;
}
