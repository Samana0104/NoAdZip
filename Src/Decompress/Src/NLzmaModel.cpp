#include "NLzmaModel.h"

#include "NArchiveError.h"

namespace NoAdZip
{

NLzmaProps NLzmaProps::FromByte(quint8 value)
{
    if(value >= 9 * 5 * 5)
    {
        ThrowDamaged();
    }
    NLzmaProps props;
    props.literalContextBits = value % 9;
    props.literalPosBits = value / 9 % 5;
    props.posBits = value / 9 / 5;
    return props;
}

quint8 NLzmaProps::ToByte() const
{
    return static_cast<quint8>((this->posBits * 5 + this->literalPosBits) * 9 + this->literalContextBits);
}

void NLzmaModel::SetProps(const NLzmaProps& props)
{
    this->literals.resize(LITERAL_PROB_COUNT << (props.literalContextBits + props.literalPosBits));
}

void NLzmaModel::Reset()
{
    static_assert(std::is_trivially_copyable_v<NProbs> && sizeof(NProbs) % sizeof(NProb) == 0);
    std::fill_n(reinterpret_cast<NProb*>(&this->probs), sizeof(NProbs) / sizeof(NProb), PROB_START);
    std::fill(this->literals.begin(), this->literals.end(), PROB_START);
}

}
