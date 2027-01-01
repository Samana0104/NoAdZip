#include "NHumanBones.h"

#include <QHash>
#include <QRegularExpression>
#include <QSet>

#include "NArchiveError.h"

namespace NoAdZip
{

namespace
{

const QString LEFT = QStringLiteral("left");
const QString RIGHT = QStringLiteral("right");

// The bones that no avatar can be without. The ones for the sides have no side here.
constexpr std::array CENTER_BONES{ "hips", "spine", "head" };
constexpr std::array SIDE_BONES{ "UpperLeg", "LowerLeg", "Foot", "UpperArm", "LowerArm", "Hand" };

[[nodiscard]] QJsonObject MakeBone(qsizetype node)
{
    return { { QStringLiteral("node"), node } };
}

}

NHumanBones::NName NHumanBones::Split(const QString& name)
{
    static const QRegularExpression WORD(QStringLiteral("[A-Z]+(?![a-z])|[A-Z]?[a-z]+"));
    static const QSet<QString> FILLERS{ QStringLiteral("j"), QStringLiteral("c"), QStringLiteral("bip"), QStringLiteral("bone"), QStringLiteral("def"), QStringLiteral("org"), QStringLiteral("mixamorig") };
    NName result;
    for(const QRegularExpressionMatch& match : WORD.globalMatch(name.section(QLatin1Char(':'), -1)))
    {
        const QString word = match.captured().toLower();
        if(word == QLatin1StringView("l") || word == LEFT)
        {
            result.side = LEFT;
        }
        else if(word == QLatin1StringView("r") || word == RIGHT)
        {
            result.side = RIGHT;
        }
        else if(!FILLERS.contains(word))
        {
            result.part += word;
        }
    }
    return result;
}

QJsonObject NHumanBones::Find(const QJsonArray& nodes)
{
    static const QHash<QString, QString> CENTERS{
        { QStringLiteral("hips"), QStringLiteral("hips") }, { QStringLiteral("hip"), QStringLiteral("hips") }, { QStringLiteral("pelvis"), QStringLiteral("hips") }, { QStringLiteral("chest"), QStringLiteral("chest") }, { QStringLiteral("upperchest"), QStringLiteral("upperChest") }, { QStringLiteral("neck"), QStringLiteral("neck") }, { QStringLiteral("head"), QStringLiteral("head") }
    };
    static const QHash<QString, QString> SIDES{
        { QStringLiteral("upperleg"), QStringLiteral("UpperLeg") }, { QStringLiteral("upleg"), QStringLiteral("UpperLeg") }, { QStringLiteral("thigh"), QStringLiteral("UpperLeg") }, { QStringLiteral("lowerleg"), QStringLiteral("LowerLeg") }, { QStringLiteral("knee"), QStringLiteral("LowerLeg") }, { QStringLiteral("calf"), QStringLiteral("LowerLeg") }, { QStringLiteral("shin"), QStringLiteral("LowerLeg") }, { QStringLiteral("foot"), QStringLiteral("Foot") }, { QStringLiteral("ankle"), QStringLiteral("Foot") }, { QStringLiteral("toe"), QStringLiteral("Toes") }, { QStringLiteral("toes"), QStringLiteral("Toes") }, { QStringLiteral("toebase"), QStringLiteral("Toes") }, { QStringLiteral("ball"), QStringLiteral("Toes") }, { QStringLiteral("shoulder"), QStringLiteral("Shoulder") }, { QStringLiteral("clavicle"), QStringLiteral("Shoulder") }, { QStringLiteral("arm"), QStringLiteral("UpperArm") }, { QStringLiteral("upperarm"), QStringLiteral("UpperArm") }, { QStringLiteral("forearm"), QStringLiteral("LowerArm") }, { QStringLiteral("lowerarm"), QStringLiteral("LowerArm") }, { QStringLiteral("elbow"), QStringLiteral("LowerArm") }, { QStringLiteral("hand"), QStringLiteral("Hand") }, { QStringLiteral("wrist"), QStringLiteral("Hand") }
    };
    static const QStringList SPINES{ QStringLiteral("spine"), QStringLiteral("chest"), QStringLiteral("upperChest") };
    QJsonObject bones;
    std::vector<std::pair<QString, qsizetype>> legs; // that do not say which half they are
    qsizetype spineCount = 0;
    const auto add = [&bones](const QString& bone, qsizetype node)
    {
        if(!bone.isEmpty() && !bones.contains(bone))
        {
            bones.insert(bone, MakeBone(node));
        }
    };
    for(qsizetype index = 0; index < nodes.size(); index++)
    {
        const QJsonObject node = nodes[index].toObject();
        if(node.contains(QStringLiteral("mesh"))) // can have the name of a part of the body too
        {
            continue;
        }
        const NName name = Split(node.value(QStringLiteral("name")).toString());
        if(name.side.isEmpty() && name.part == QLatin1StringView("spine") && spineCount < SPINES.size())
        {
            add(SPINES[spineCount], index);
            spineCount++;
        }
        else if(name.side.isEmpty())
        {
            add(CENTERS.value(name.part), index);
        }
        else if(name.part == QLatin1StringView("leg"))
        {
            legs.emplace_back(name.side, index);
        }
        else if(SIDES.contains(name.part))
        {
            add(name.side + SIDES.value(name.part), index);
        }
    }
    for(const auto& [side, node] : legs)
    {
        add(side + (bones.contains(side + QStringLiteral("UpperLeg")) ? QStringLiteral("LowerLeg") : QStringLiteral("UpperLeg")), node);
    }

    QStringList needed;
    for(const char* const bone : CENTER_BONES)
    {
        needed.push_back(QLatin1StringView(bone));
    }
    for(const char* const bone : SIDE_BONES)
    {
        needed.push_back(LEFT + QLatin1StringView(bone));
        needed.push_back(RIGHT + QLatin1StringView(bone));
    }
    for(const QString& bone : needed)
    {
        if(!bones.contains(bone))
        {
            ThrowUnsupported(QStringLiteral("bone: ") + bone);
        }
    }
    return bones;
}

QJsonObject NHumanBones::Make(QJsonObject& scene, const std::array<double, 3>& least, const std::array<double, 3>& most)
{
    // Where the joints of a person with stretched arms are. The height is a part of the whole height, and so is the way to the side.
    struct NJoint
    {
        const char* name;
        const char* parent; // has to come before this one
        double side;
        double height;
        bool isInArm = false;
    };
    constexpr std::array CENTERS{ NJoint{ "hips", "", 0, 0.53 }, NJoint{ "spine", "hips", 0, 0.6 }, NJoint{ "chest", "spine", 0, 0.7 }, NJoint{ "neck", "chest", 0, 0.83 }, NJoint{ "head", "neck", 0, 0.88 } };
    constexpr std::array SIDES{ NJoint{ "UpperLeg", "hips", 0.05, 0.5 }, NJoint{ "LowerLeg", "UpperLeg", 0.05, 0.27 }, NJoint{ "Foot", "LowerLeg", 0.05, 0.05 }, NJoint{ "UpperArm", "chest", 0.1, 0.81, true }, NJoint{ "LowerArm", "UpperArm", 0.25, 0.81, true }, NJoint{ "Hand", "LowerArm", 0.4, 0.81, true } };
    constexpr double WIDEST_HAND = 0.85; // of the half of the width
    constexpr double HAND_SIDE = 0.4;
    const double height = most[1] - least[1];
    const double middleX = (least[0] + most[0]) / 2;
    const double middleZ = (least[2] + most[2]) / 2;
    const double armScale = height > 0 ? std::min(1.0, (most[0] - least[0]) / 2 * WIDEST_HAND / (HAND_SIDE * height)) : 1;
    QJsonArray nodes = scene.value(QStringLiteral("nodes")).toArray();
    struct NPlace
    {
        qsizetype node = 0;
        std::array<double, 3> position{};
    };
    QHash<QString, NPlace> places;
    QJsonObject bones;
    const auto add = [&](const QString& name, const QString& parent, const std::array<double, 3>& position)
    {
        const std::array<double, 3> origin = places.value(parent).position;
        const qsizetype index = nodes.size();
        nodes.append(QJsonObject{ { QStringLiteral("name"), name }, { QStringLiteral("translation"), QJsonArray{ position[0] - origin[0], position[1] - origin[1], position[2] - origin[2] } } });
        if(!parent.isEmpty())
        {
            const qsizetype parentIndex = places.value(parent).node;
            QJsonObject above = nodes[parentIndex].toObject();
            QJsonArray children = above.value(QStringLiteral("children")).toArray();
            children.append(index);
            above.insert(QStringLiteral("children"), children);
            nodes[parentIndex] = above;
        }
        places.insert(name, { index, position });
        bones.insert(name, MakeBone(index));
    };
    for(const NJoint& joint : CENTERS)
    {
        add(QLatin1StringView(joint.name), QLatin1StringView(joint.parent), { middleX, least[1] + joint.height * height, middleZ });
    }
    for(const auto& [side, direction] : { std::pair(LEFT, 1.0), std::pair(RIGHT, -1.0) }) // avatars look to us
    {
        for(const NJoint& joint : SIDES)
        {
            const QString parent = QLatin1StringView(joint.parent);
            const double way = joint.side * height * (joint.isInArm ? armScale : 1) * direction;
            add(side + QLatin1StringView(joint.name), places.contains(parent) ? parent : side + parent, { middleX + way, least[1] + joint.height * height, middleZ });
        }
    }

    // Everything that was at the top now hangs on a node that takes back the move of the hips.
    const NPlace hips = places.value(QStringLiteral("hips"));
    const qsizetype sceneIndex = scene.value(QStringLiteral("scene")).toInt();
    QJsonArray scenes = scene.value(QStringLiteral("scenes")).toArray();
    QJsonObject top = scenes.at(sceneIndex).toObject();
    const qsizetype holder = nodes.size();
    nodes.append(QJsonObject{ { QStringLiteral("name"), QStringLiteral("body") }, { QStringLiteral("translation"), QJsonArray{ -hips.position[0], -hips.position[1], -hips.position[2] } }, { QStringLiteral("children"), top.value(QStringLiteral("nodes")) } });
    QJsonObject hipsNode = nodes[hips.node].toObject();
    QJsonArray children = hipsNode.value(QStringLiteral("children")).toArray();
    children.append(holder);
    hipsNode.insert(QStringLiteral("children"), children);
    nodes[hips.node] = hipsNode;
    top.insert(QStringLiteral("nodes"), QJsonArray{ hips.node });
    scenes.replace(sceneIndex, top);
    scene.insert(QStringLiteral("scenes"), scenes);
    scene.insert(QStringLiteral("nodes"), nodes);
    return bones;
}

}
