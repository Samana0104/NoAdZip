#include "NLzma2Decoder.h"

namespace NoAdZip
{

namespace
{

// The first byte of a chunk
constexpr quint8 CONTROL_END = 0x00;
constexpr quint8 CONTROL_COPY_RESET = 0x01; // uncompressed, starts a new dictionary
constexpr quint8 CONTROL_COPY = 0x02;       // uncompressed
constexpr quint8 CONTROL_PACKED = 0x80;
constexpr quint8 CONTROL_STATE_RESET = 0xA0;
constexpr quint8 CONTROL_NEW_PROPS = 0xC0;
constexpr quint8 CONTROL_NEW_DICTIONARY = 0xE0;

constexpr quint8 MAX_DICTIONARY_PROPERTY = 40;
constexpr quint32 MAX_LITERAL_BITS = 4; // limit for the sum of both literal settings

}

NLzma2Decoder::NLzma2Decoder(NInputPtr input, quint32 dictionarySize, bool isPart)
    : NLzmaDecoder(std::move(input), dictionarySize)
    , isPart(isPart)
{
}

quint32 NLzma2Decoder::GetDictionarySize(quint8 property)
{
    if(property > MAX_DICTIONARY_PROPERTY)
    {
        ThrowDamaged();
    }
    quint32 size = 0xFFFFFFFF;
    if(property < MAX_DICTIONARY_PROPERTY)
    {
        size = (2U | (property & 1U)) << (property / 2 + 11);
    }
    return size;
}

void NLzma2Decoder::Decode()
{
    while(this->writePos < this->writeLimit && !this->isFinished)
    {
        if(this->chunkSize == 0)
        {
            ReadChunkHeader();
            continue;
        }

        const size_t start = this->writePos;
        const size_t limit = std::min(this->writeLimit, start + this->chunkSize);
        if(this->isChunkPacked)
        {
            const bool hasMore = DecodeUntil(limit);
            const size_t count = this->writePos - start;
            if(!hasMore || count > this->chunkSize)
            {
                ThrowDamaged();
            }
            this->chunkSize -= count;
            if(this->chunkSize == 0)
            {
                this->range.pos = this->input->pos;
                this->input->Fill();
                this->range.pos = this->input->pos;
                this->range.Normalize();
                this->input->pos = this->range.pos;
                if(!this->range.IsFinished() || this->input->GetOffset() != this->chunkEnd)
                {
                    ThrowDamaged();
                }
            }
        }
        else
        {
            const size_t count = this->input->ReadSome(this->window + start, limit - start);
            if(count == 0)
            {
                ThrowDamaged();
            }
            this->writePos += count;
            this->chunkSize -= count;
        }
    }
}

void NLzma2Decoder::ReadChunkHeader()
{
    const quint8 control = this->isPart && this->input->IsAtEnd() ? CONTROL_END : this->input->ReadU8();
    if(control == CONTROL_END)
    {
        this->isFinished = true;
        return;
    }

    if(control == CONTROL_COPY_RESET || control >= CONTROL_NEW_DICTIONARY)
    {
        ResetPosition();
        this->needsDictionary = false;
        this->needsProps = true;
    }
    else if(this->needsDictionary)
    {
        ThrowDamaged();
    }

    std::array<quint8, 4> sizes{};
    if(control < CONTROL_PACKED)
    {
        this->dictionaryStart = std::numeric_limits<size_t>::max(); // the copied bytes count
        if(control > CONTROL_COPY)
        {
            ThrowDamaged();
        }
        this->input->ReadExact(sizes.data(), sizeof(quint16));
        this->chunkSize = qFromBigEndian<quint16>(sizes.data()) + size_t{ 1 };
        this->isChunkPacked = false;
        return;
    }

    this->input->ReadExact(sizes.data(), sizes.size());
    this->chunkSize = ((control & 0x1FU) << 16) + qFromBigEndian<quint16>(sizes.data()) + size_t{ 1 };
    const quint32 packedSize = qFromBigEndian<quint16>(sizes.data() + 2) + 1U;
    if(control >= CONTROL_NEW_PROPS)
    {
        const NLzmaProps props = NLzmaProps::FromByte(this->input->ReadU8());
        if(props.literalContextBits + props.literalPosBits > MAX_LITERAL_BITS)
        {
            ThrowDamaged();
        }
        SetProps(props);
        this->needsProps = false;
    }
    else if(this->needsProps)
    {
        ThrowDamaged();
    }
    else if(control >= CONTROL_STATE_RESET)
    {
        ResetState();
    }
    this->isChunkPacked = true;
    this->chunkEnd = this->input->GetOffset() + packedSize;
    StartRange();
}

}
