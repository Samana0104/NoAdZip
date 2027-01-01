#pragma once

#include <QJsonArray>
#include <QJsonObject>

namespace NoAdZip
{

// The bones that an avatar needs, and the nodes of a glTF scene that stand for them
class NHumanBones final
{
public:
    NHumanBones() = delete;

    // Finds the bones by the names that Blender, Mixamo, Unity, and others give them.
    // The result has the numbers of the nodes by the names of VRM. Throws UNSUPPORTED if an important one is missing.
    [[nodiscard]] static QJsonObject Find(const QJsonArray& nodes);
    // For a scene without bones: adds some in the shape of a person, and hangs everything on the middle one.
    // least, most: the corners of the box around the scene
    [[nodiscard]] static QJsonObject Make(QJsonObject& scene, const std::array<double, 3>& least, const std::array<double, 3>& most);

private:
    // The side of a bone and its plain name
    struct NName
    {
        QString side; // left, right, or empty
        QString part;
    };

    [[nodiscard]] static NName Split(const QString& name);
};

}
