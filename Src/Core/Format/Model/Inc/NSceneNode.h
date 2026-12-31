#pragma once

#include <QByteArray>
#include <QHash>
#include <QString>

namespace NoAdZip
{

struct NSceneNode;
using NSceneNodePtr = std::shared_ptr<const NSceneNode>;

// A thing in a VRML or X3D scene. Both have the same things, and are only written in other ways.
struct NSceneNode
{
    QByteArray type;
    QByteArray name;                      // may be empty
    QHash<QByteArray, QByteArray> fields; // as they are written, without the brackets
    std::vector<NSceneNodePtr> children;  // the same thing can be in several places

    // Throw DAMAGED for a broken file.
    [[nodiscard]] static NSceneNodePtr ReadText(const QByteArray& text);
    [[nodiscard]] static NSceneNodePtr ReadXml(const QByteArray& xml);

    // The first child of one of these types, or nullptr
    [[nodiscard]] const NSceneNode* Find(std::initializer_list<QByteArrayView> types) const;
    [[nodiscard]] std::vector<double> GetNumbers(const QByteArray& field) const;
    [[nodiscard]] double GetNumber(const QByteArray& field, double missing) const;
    // Fills in what the field does not say.
    template <size_t SIZE>
    [[nodiscard]] std::array<double, SIZE> GetVector(const QByteArray& field, std::array<double, SIZE> missing) const
    {
        const std::vector<double> numbers = GetNumbers(field);
        std::copy_n(numbers.begin(), std::min(numbers.size(), SIZE), missing.begin());
        return missing;
    }
    [[nodiscard]] bool GetSwitch(const QByteArray& field, bool missing) const;
    [[nodiscard]] QString GetFirstText(const QByteArray& field) const;
};

}
