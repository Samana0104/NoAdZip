#include "NMszipDecoder.h"

namespace NoAdZip
{

NMszipDecoder::NMszipDecoder(NInputPtr input)
    : input(std::move(input))
    , inflate(this->input)
{
}

size_t NMszipDecoder::Read(quint8* out, size_t size)
{
    size_t count = 0;
    while(count == 0)
    {
        if(!this->isInBlock)
        {
            if(this->input->IsAtEnd())
            {
                break;
            }
            if(this->input->ReadU8() != 'C' || this->input->ReadU8() != 'K')
            {
                ThrowDamaged();
            }
            this->inflate.Restart();
            this->isInBlock = true;
        }
        count = this->inflate.Read(out, size);
        this->isInBlock = count > 0;
    }
    return count;
}

}
