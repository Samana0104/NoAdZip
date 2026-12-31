#include "NUsdLayer.h"

#include "NUsdCrate.h"
#include "NUsdText.h"

namespace NoAdZip
{

NUsdValue NUsdPrim::Read(const QByteArray& property) const
{
    const auto found = this->properties.constFind(property);
    NUsdValue value;
    if(found != this->properties.cend() && found->read != nullptr)
    {
        value = found->read();
    }
    return value;
}

QByteArray NUsdPrim::ReadText(const QByteArray& property) const
{
    const NUsdValue value = Read(property);
    return value.texts.empty() ? QByteArray() : value.texts.front();
}

double NUsdPrim::ReadNumber(const QByteArray& property, double missing) const
{
    const NUsdValue value = Read(property);
    return value.numbers.empty() ? missing : value.numbers.front();
}

NUsdLayer::NUsdLayer(const NFileReaderPtr& file)
{
    this->prims = file->Peek(0, HEAD_SIZE) == NUsdCrate::MAGIC ? NUsdCrate::Read(file) : NUsdText::Read(file);
    for(size_t number = 0; number < this->prims.size(); number++)
    {
        this->numbers.insert(this->prims[number].path, number);
    }
}

bool NUsdLayer::IsMatch(const QByteArray& head)
{
    const bool isMatch = head.startsWith(NUsdCrate::MAGIC) || head.startsWith(NUsdText::MAGIC);
    return isMatch;
}

const std::vector<NUsdPrim>& NUsdLayer::GetPrims() const
{
    return this->prims;
}

const NUsdPrim* NUsdLayer::Find(const QByteArray& path) const
{
    const auto found = this->numbers.constFind(path);
    return found == this->numbers.cend() ? nullptr : &this->prims[*found];
}

}
