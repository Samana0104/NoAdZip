#include "NFlacBlock.h"

#include "NArchiveError.h"
#include "NFlacFrame.h"
#include "NMemorySource.h"

namespace NoAdZip
{

NFlacBlock::NSound NFlacBlock::Unpack(std::span<const quint8> packed, size_t count)
{
    constexpr unsigned CHANNELS = 2;
    constexpr unsigned SAMPLE_BITS = 16;
    const NInputPtr input = MakeInput(std::make_unique<NMemorySource>(QByteArray(reinterpret_cast<const char*>(packed.data()), static_cast<qsizetype>(packed.size()))));
    NMsbBitReader bits(*input);
    NFlacFrame frame;
    NSound sound;
    sound.samples.reserve(count);
    while(sound.samples.size() < count)
    {
        const std::optional<NFlacFrame::NHead> head = NFlacFrame::ReadHead(bits);
        if(!head || head->channels != CHANNELS || head->count * CHANNELS > count - sound.samples.size())
        {
            ThrowDamaged();
        }
        frame.ReadBody(bits, *head, SAMPLE_BITS, sound.samples);
        static_cast<void>(bits.Read(16)); // checksum
    }
    bits.AlignToByte();
    sound.packedSize = static_cast<size_t>(input->GetOffset());
    return sound;
}

}
