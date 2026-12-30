#include "NLea.h"

#include <QtEndian>

namespace NoAdZip
{

namespace
{

constexpr std::array<quint32, 8> DELTA{ 0xC3EFE9DB, 0x44626B02, 0x79E27C8A, 0x78DF30EC, 0x715EA49E, 0xC785DA0A, 0xE04EF22A, 0xE5C40957 };
constexpr std::array<int, 6> KEY_ROTATIONS{ 1, 3, 6, 11, 13, 17 };
constexpr size_t SHORT_KEY_WORDS = 4;

}

NLea::NLea(const QByteArray& key)
{
    Q_ASSERT(key.size() == 16 || key.size() == 32);
    const size_t keyWords = static_cast<size_t>(key.size()) / sizeof(quint32);
    std::array<quint32, 8> state{};
    qFromLittleEndian<quint32>(key.constData(), static_cast<qsizetype>(keyWords), state.data());
    const bool isShort = keyWords == SHORT_KEY_WORDS;
    this->roundKeys.resize(isShort ? 24 : 32);
    for(size_t round = 0; round < this->roundKeys.size(); round++)
    {
        const quint32 delta = std::rotl(DELTA[round % keyWords], static_cast<int>(round));
        const size_t count = isShort ? SHORT_KEY_WORDS : KEY_ROTATIONS.size();
        std::array<quint32, 6> words{};
        for(size_t index = 0; index < count; index++)
        {
            quint32& value = state[isShort ? index : (6 * round + index) % keyWords];
            value = std::rotl(value + std::rotl(delta, static_cast<int>(index)), KEY_ROTATIONS[index]);
            words[index] = value;
        }
        this->roundKeys[round] = isShort ? std::array<quint32, 6>{ words[0], words[1], words[2], words[1], words[3], words[1] } : words;
    }
}

void NLea::Encrypt(std::span<NBlock> blocks) const
{
    for(NBlock& block : blocks)
    {
        std::array<quint32, 4> x;
        qFromLittleEndian<quint32>(block.data(), x.size(), x.data());
        for(const std::array<quint32, 6>& key : this->roundKeys)
        {
            const quint32 first = x[0];
            x[0] = std::rotl((x[0] ^ key[0]) + (x[1] ^ key[1]), 9);
            x[1] = std::rotr((x[1] ^ key[2]) + (x[2] ^ key[3]), 5);
            x[2] = std::rotr((x[2] ^ key[4]) + (x[3] ^ key[5]), 3);
            x[3] = first;
        }
        qToLittleEndian<quint32>(x.data(), x.size(), block.data());
    }
}

}
