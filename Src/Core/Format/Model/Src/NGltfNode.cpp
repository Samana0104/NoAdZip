#include "NGltfNode.h"

namespace NoAdZip
{

NModelPlace NGltfNode::GetPlace(const QJsonObject& node)
{
    const QJsonArray matrix = node.value(QStringLiteral("matrix")).toArray();
    NModelPlace place;
    if(matrix.size() == static_cast<qsizetype>(place.cells.size()))
    {
        for(size_t cell = 0; cell < place.cells.size(); cell++)
        {
            place.cells[cell] = GetCell(matrix, static_cast<qsizetype>(cell), 0);
        }
    }
    else
    {
        const QJsonArray move = node.value(QStringLiteral("translation")).toArray();
        const QJsonArray turn = node.value(QStringLiteral("rotation")).toArray();
        const QJsonArray scale = node.value(QStringLiteral("scale")).toArray();
        place = NModelPlace::Move(GetCell(move, 0, 0), GetCell(move, 1, 0), GetCell(move, 2, 0)) * (NModelPlace::Turn(GetCell(turn, 0, 0), GetCell(turn, 1, 0), GetCell(turn, 2, 0), GetCell(turn, 3, 1)) * NModelPlace::Scale(GetCell(scale, 0, 1), GetCell(scale, 1, 1), GetCell(scale, 2, 1)));
    }
    return place;
}

double NGltfNode::GetCell(const QJsonArray& numbers, qsizetype index, double fallback)
{
    const double number = numbers.at(index).toDouble(fallback);
    return number;
}

}
