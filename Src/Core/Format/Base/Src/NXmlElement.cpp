#include "NXmlElement.h"

#include <QXmlStreamReader>

#include "NArchiveError.h"

namespace NoAdZip
{

NXmlElement NXmlElement::ReadTree(const QByteArray& data)
{
    constexpr size_t MAX_DEPTH = 200;
    NXmlElement root;
    std::vector<NXmlElement*> open{ &root };
    QXmlStreamReader reader(data);
    while(!reader.atEnd())
    {
        switch(reader.readNext())
        {
        case QXmlStreamReader::StartElement:
        {
            if(open.size() > MAX_DEPTH)
            {
                ThrowDamaged();
            }
            NXmlElement& added = open.back()->children.emplace_back();
            added.name = reader.name().toString();
            added.attributes = reader.attributes();
            open.push_back(&added); // stays valid, because its neighbors come after it is closed
            break;
        }
        case QXmlStreamReader::Characters:
            if(!reader.isWhitespace())
            {
                open.back()->text += reader.text();
            }
            break;
        case QXmlStreamReader::EndElement:
            open.pop_back();
            break;
        default:
            break;
        }
    }
    if(reader.hasError() && root.children.empty())
    {
        ThrowDamaged();
    }
    return root;
}

const NXmlElement* NXmlElement::Find(QLatin1StringView child) const
{
    const auto found = std::ranges::find(this->children, child, &NXmlElement::name);
    return found == this->children.end() ? nullptr : &*found;
}

const NXmlElement* NXmlElement::FindDeep(QLatin1StringView wanted) const
{
    const NXmlElement* found = Find(wanted);
    for(size_t index = 0; index < this->children.size() && found == nullptr; index++)
    {
        found = this->children[index].FindDeep(wanted);
    }
    return found;
}

QString NXmlElement::GetAttribute(QLatin1StringView attribute) const
{
    const QString value = this->attributes.value(attribute).toString();
    return value;
}

size_t NXmlElement::GetNumber(QLatin1StringView attribute, size_t missing) const
{
    bool isNumber = false;
    const size_t value = this->attributes.value(attribute).toUInt(&isNumber);
    return isNumber ? value : missing;
}

double NXmlElement::GetDecimal(QLatin1StringView attribute, double missing) const
{
    bool isNumber = false;
    const double value = this->attributes.value(attribute).toDouble(&isNumber);
    return isNumber ? value : missing;
}

QString NXmlElement::GetChildText(QLatin1StringView child) const
{
    const NXmlElement* const found = Find(child);
    return found == nullptr ? QString() : found->text.trimmed();
}

}
