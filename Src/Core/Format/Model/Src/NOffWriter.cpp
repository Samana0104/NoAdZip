#include "NOffWriter.h"

#include "NModelInput.h"
#include "NModelText.h"

namespace NoAdZip
{

QStringList NOffWriter::GetSuffixes() const
{
    return { QStringLiteral("off") };
}

void NOffWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    const NModelInput model(job, input);
    const bool hasColors = std::ranges::any_of(model.GetMeshes(), [](const NModelInput::NMesh& mesh)
                                               {
                                                   return !mesh.shape.colors.empty();
                                               });
    QByteArray points;
    QByteArray faces;
    size_t pointCount = 0;
    size_t faceCount = 0;
    for(const NModelInput::NMesh& mesh : model.GetMeshes())
    {
        for(size_t point = 0; point < mesh.shape.points.size(); point++)
        {
            NModelText::AddNumbers(points, mesh.shape.points[point]);
            if(hasColors)
            {
                points += ' ' + NModelText::ToText(mesh.shape.colors.empty() ? std::array{ 1.0F, 1.0F, 1.0F } : mesh.shape.colors[point]) + " 1";
            }
            points += '\n';
        }
        size_t start = 0;
        for(const NModelMesh::NFace& face : mesh.shape.faces)
        {
            faces += QByteArray::number(static_cast<qulonglong>(face.end - start));
            for(; start < face.end; start++)
            {
                faces += ' ' + QByteArray::number(static_cast<qulonglong>(pointCount + mesh.shape.corners[start].point));
            }
            faces += '\n';
            faceCount++;
        }
        pointCount += mesh.shape.points.size();
    }
    out.Write(QByteArray(hasColors ? "COFF\n" : "OFF\n") + QByteArray::number(static_cast<qulonglong>(pointCount)) + ' ' + QByteArray::number(static_cast<qulonglong>(faceCount)) + " 0\n");
    out.Write(points);
    out.Write(faces);
}

}
