#include "NStlWriter.h"

#include "NArchiveError.h"
#include "NByteBuilder.h"
#include "NModelInput.h"
#include "NPackField.h"

namespace NoAdZip
{

QStringList NStlWriter::GetSuffixes() const
{
    return { QStringLiteral("stl") };
}

void NStlWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    constexpr qsizetype HEADER_SIZE = 80;
    using NVector = std::array<float, 3>;
    const NModelInput model(job, input);
    NByteBuilder data;
    quint64 count = 0;
    for(const NModelInput::NMesh& mesh : model.GetMeshes())
    {
        const std::vector<NVector>& points = mesh.shape.points;
        NModelInput::ForEachTriangle(mesh.shape, [&data, &count, &points](const std::array<NModelMesh::NCorner, 3>& corners, [[maybe_unused]] int material)
                                     {
                                         const std::array<NVector, 3> places{ points[corners[0].point], points[corners[1].point], points[corners[2].point] };
                                         NVector along{};
                                         NVector across{};
                                         for(size_t axis = 0; axis < along.size(); axis++)
                                         {
                                             along[axis] = places[1][axis] - places[0][axis];
                                             across[axis] = places[2][axis] - places[0][axis];
                                         }
                                         NVector normal{ along[1] * across[2] - along[2] * across[1], along[2] * across[0] - along[0] * across[2], along[0] * across[1] - along[1] * across[0] };
                                         const float length = std::sqrt(normal[0] * normal[0] + normal[1] * normal[1] + normal[2] * normal[2]);
                                         for(float& value : normal)
                                         {
                                             value = length > 0 ? value / length : 0;
                                         }
                                         for(const NVector& vector : { normal, places[0], places[1], places[2] })
                                         {
                                             for(const float value : vector)
                                             {
                                                 data.AddLe(std::bit_cast<quint32>(value));
                                             }
                                         }
                                         data.AddLe(quint16{ 0 });
                                         count++;
                                     });
    }
    if(count == 0)
    {
        ThrowUnsupported(model.GetMeshes().front().name);
    }
    NByteBuilder head;
    head.AddBytes(NPackField::Pad(QByteArrayLiteral("NoAdZip"), HEADER_SIZE));
    head.AddLe(NPackField::Fit<quint32>(count));
    out.Write(head.GetBytes());
    out.Write(data.GetBytes());
}

}
