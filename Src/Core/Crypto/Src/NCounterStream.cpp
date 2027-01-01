#include "NCounterStream.h"

#include <QtEndian>

namespace NoAdZip
{

NCounterStream::NCounterStream(std::unique_ptr<NBlockCipher> cipher, NCounterKind kind)
    : cipher(std::move(cipher))
    , kind(kind)
    , counter(kind == NCounterKind::LITTLE_ENDIAN_FROM_ONE ? 1 : 0)
    , keyStream(BLOCKS_AT_ONCE)
{
}

void NCounterStream::MakeKeyStream()
{
    for(NBlockCipher::NBlock& block : this->keyStream)
    {
        block.fill(0);
        if(this->kind == NCounterKind::LITTLE_ENDIAN_FROM_ONE)
        {
            qToLittleEndian<quint64>(this->counter, block.data());
        }
        else
        {
            qToBigEndian<quint64>(this->counter, block.data() + sizeof(quint64));
        }
        this->counter++;
    }
    this->cipher->Encrypt(this->keyStream);
    this->keyPos = 0;
}

void NCounterStream::Apply(quint8* data, size_t size)
{
    size_t done = 0;
    while(done < size)
    {
        if(this->keyPos == KEY_BYTES)
        {
            MakeKeyStream();
        }
        const size_t step = std::min(size - done, KEY_BYTES - this->keyPos);
        const quint8* key = this->keyStream.front().data() + this->keyPos;
        for(size_t index = 0; index < step; index++)
        {
            data[done + index] ^= key[index];
        }
        done += step;
        this->keyPos += step;
    }
}

}
