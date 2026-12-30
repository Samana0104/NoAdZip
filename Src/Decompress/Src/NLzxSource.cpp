#include "NLzxSource.h"

namespace NoAdZip
{

NLzxSource::NLzxSource(NInputPtr input, const NLzxStyle& style, quint64 size)
    : decoder(std::move(input), style, size)
    , frame(style.isImage ? static_cast<size_t>(size) : NLzxDecoder::FRAME_SIZE)
{
}

void NLzxSource::ReadFrame()
{
    constexpr quint8 CALL_OPCODE = 0xE8;
    constexpr size_t CALL_SIZE = 5;
    constexpr size_t MIN_TAIL = 10;                                              // the last bytes of a frame are never changed
    constexpr quint64 MAX_POSITION = 32768 * quint64{ NLzxDecoder::FRAME_SIZE }; // code after this is never changed

    this->frameStart += this->frameSize;
    this->frameSize = this->decoder.ReadFully(this->frame.data(), this->frame.size());
    this->readPos = 0;
    const qint64 translationSize = this->decoder.GetTranslationSize();
    if(translationSize == 0 || this->frameStart >= MAX_POSITION || this->frameSize <= MIN_TAIL)
    {
        return;
    }
    const size_t limit = this->frameSize - MIN_TAIL;
    size_t pos = 0;
    while(pos < limit)
    {
        const void* found = std::memchr(this->frame.data() + pos, CALL_OPCODE, limit - pos);
        if(!found)
        {
            break;
        }
        pos = static_cast<size_t>(static_cast<const quint8*>(found) - this->frame.data());
        quint8* address = this->frame.data() + pos + 1;
        const qint64 position = static_cast<qint64>(this->frameStart + pos);
        const qint64 absolute = qFromLittleEndian<qint32>(address);
        if(absolute >= -position && absolute < translationSize)
        {
            const qint64 relative = absolute >= 0 ? absolute - position : absolute + translationSize;
            qToLittleEndian(static_cast<quint32>(relative), address);
        }
        pos += CALL_SIZE;
    }
}

size_t NLzxSource::Read(quint8* out, size_t size)
{
    if(this->readPos == this->frameSize)
    {
        ReadFrame();
    }
    const size_t count = std::min(size, this->frameSize - this->readPos);
    std::memcpy(out, this->frame.data() + this->readPos, count);
    this->readPos += count;
    return count;
}

}
