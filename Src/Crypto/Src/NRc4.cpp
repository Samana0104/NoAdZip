#include "NRc4.h"

namespace NoAdZip
{

NRc4::NRc4(const QByteArray& key)
{
    std::iota(this->state.begin(), this->state.end(), quint8{ 0 });
    quint8 other = 0;
    for(size_t index = 0; index < this->state.size() && !key.isEmpty(); index++)
    {
        other = static_cast<quint8>(other + this->state[index] + static_cast<quint8>(key[static_cast<qsizetype>(index) % key.size()]));
        std::swap(this->state[index], this->state[other]);
    }
}

quint8 NRc4::Next()
{
    this->first++;
    this->second = static_cast<quint8>(this->second + this->state[this->first]);
    std::swap(this->state[this->first], this->state[this->second]);
    const quint8 value = this->state[static_cast<quint8>(this->state[this->first] + this->state[this->second])];
    return value;
}

void NRc4::Apply(std::span<quint8> data)
{
    for(quint8& value : data)
    {
        value ^= Next();
    }
}

void NRc4::Skip(size_t size)
{
    for(size_t count = 0; count < size; count++)
    {
        static_cast<void>(Next());
    }
}

}
