#pragma once

#include <QXmlStreamAttributes>

namespace NoAdZip
{

// An XML file as a tree, for formats whose elements refer to each other
struct NXmlElement
{
    QString name;
    QXmlStreamAttributes attributes;
    QString text;
    std::vector<NXmlElement> children;

    // Returns the element above the outermost one. Damaged files give what comes before the damage. Throws DAMAGED if there is nothing.
    [[nodiscard]] static NXmlElement ReadTree(const QByteArray& data);

    // nullptr if there is none
    [[nodiscard]] const NXmlElement* Find(QLatin1StringView child) const;
    // The first element with this name anywhere below
    [[nodiscard]] const NXmlElement* FindDeep(QLatin1StringView wanted) const;
    [[nodiscard]] QString GetAttribute(QLatin1StringView attribute) const;
    [[nodiscard]] size_t GetNumber(QLatin1StringView attribute, size_t missing) const;
    [[nodiscard]] double GetDecimal(QLatin1StringView attribute, double missing = 0) const;
    // The text of a child, or an empty text
    [[nodiscard]] QString GetChildText(QLatin1StringView child) const;
};

}
