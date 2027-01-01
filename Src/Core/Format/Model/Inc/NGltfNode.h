#pragma once

#include <QJsonArray>
#include <QJsonObject>

#include "NModelMesh.h"

namespace NoAdZip
{

// The things in a glTF scene
class NGltfNode final
{
public:
    NGltfNode() = delete;

    // Where the node is, seen from the one above it
    [[nodiscard]] static NModelPlace GetPlace(const QJsonObject& node);
    // A number in a list, or fallback if there is none
    [[nodiscard]] static double GetCell(const QJsonArray& numbers, qsizetype index, double fallback);
};

}
