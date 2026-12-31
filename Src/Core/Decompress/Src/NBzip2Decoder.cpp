#include "NBzip2Decoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 BLOCK_MAGIC = 0x314159265359;
constexpr quint64 END_MAGIC = 0x177245385090;
constexpr quint32 ALZ_BLOCK_MAGIC = 0x444C5A01; // "DLZ" 1
constexpr quint32 ALZ_END_MAGIC = 0x444C5A02;   // "DLZ" 2
constexpr quint32 NSIS_BLOCK_MAGIC = 0x31;
constexpr quint32 NSIS_END_MAGIC = 0x17;
constexpr size_t STREAM_HEADER_SIZE = 4; // "BZh" and the level

}

NBzip2Decoder::NBzip2Decoder(NInputPtr input, NBzip2Kind kind)
    : input(std::move(input))
    , bits(*this->input)
    , kind(kind)
{
}

size_t NBzip2Decoder::Read(quint8* out, size_t size)
{
    while(this->readPos == this->output.size())
    {
        this->output.clear();
        this->readPos = 0;
        if(!this->isFinished)
        {
            this->isFinished = this->kind == NBzip2Kind::STANDARD ? !DecodeNext() : !DecodeNextPlain();
        }
        if(this->isFinished)
        {
            return 0;
        }
    }
    const size_t count = std::min(size, this->output.size() - this->readPos);
    std::memcpy(out, this->output.data() + this->readPos, count);
    this->readPos += count;
    return count;
}

bool NBzip2Decoder::ReadStreamHeader()
{
    std::array<quint8, STREAM_HEADER_SIZE> header{};
    size_t size = 0;
    while(size < header.size())
    {
        const size_t count = this->input->ReadSome(header.data() + size, header.size() - size);
        if(count == 0)
        {
            break;
        }
        size += count;
    }
    const bool isHeader = size == header.size() && header[0] == 'B' && header[1] == 'Z' && header[2] == 'h' && header[3] >= '1' && header[3] <= '9';
    if(!isHeader && this->isFirstStream)
    {
        ThrowDamaged();
    }
    // Anything else after a complete stream is not ours, for example padding.
    if(isHeader)
    {
        this->level = header[3] - '0';
        this->streamCrc = 0;
        this->isFirstStream = false;
    }
    return isHeader;
}

bool NBzip2Decoder::DecodeNext()
{
    while(true)
    {
        if(this->level == 0 && !ReadStreamHeader())
        {
            return false;
        }
        quint64 magic = this->bits.Read(24);
        magic = (magic << 24) | this->bits.Read(24);
        if(magic == BLOCK_MAGIC)
        {
            this->bits.Fill();
            const quint32 blockCrc = this->bits.Peek(32);
            this->streamCrc = std::rotl(this->streamCrc, 1) ^ blockCrc;
            this->block.Decode(this->bits, this->level, true, this->output);
            return true;
        }
        if(magic != END_MAGIC)
        {
            ThrowDamaged();
        }
        const quint32 expectedCrc = this->bits.Read(32);
        this->bits.AlignToByte();
        if(expectedCrc != this->streamCrc)
        {
            throw NArchiveError(NArchiveErrorKind::CHECKSUM);
        }
        this->level = 0;
    }
}

bool NBzip2Decoder::DecodeNextPlain()
{
    const bool isAlz = this->kind == NBzip2Kind::ALZ;
    const quint32 magic = this->bits.Read(isAlz ? 32 : 8);
    if(magic == (isAlz ? ALZ_END_MAGIC : NSIS_END_MAGIC))
    {
        return false;
    }
    if(magic != (isAlz ? ALZ_BLOCK_MAGIC : NSIS_BLOCK_MAGIC))
    {
        ThrowDamaged();
    }
    this->block.Decode(this->bits, NBzip2Block::MAX_LEVEL, false, this->output);
    return true;
}

}
