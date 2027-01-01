#include "NAlembicWriter.h"

#include "NAlembicBuilder.h"
#include "NModelInput.h"
#include "NModelNames.h"

namespace NoAdZip
{

namespace
{

using NProperty = NAlembicBuilder::NProperty;
using NObject = NAlembicBuilder::NObject;

constexpr QByteArrayView FOR_POINTS = "vtx";
constexpr QByteArrayView FOR_CORNERS = "fvr";
constexpr quint32 VECTOR_SIZE = 3;

template <size_t SIZE>
[[nodiscard]] std::vector<float> Flatten(const std::vector<std::array<float, SIZE>>& vectors)
{
    std::vector<float> numbers;
    numbers.reserve(vectors.size() * SIZE);
    for(const std::array<float, SIZE>& vector : vectors)
    {
        numbers.insert(numbers.end(), vector.begin(), vector.end());
    }
    return numbers;
}

[[nodiscard]] QByteArray MakeSchema(const QByteArray& name, const QByteArray& property)
{
    // Places are the only things here that are not a shape.
    QByteArray details = "schema=" + name + (name.contains("Xform") ? "" : ";schemaBaseType=AbcGeom_GeomBase_v1");
    details += property.isEmpty() ? QByteArray() : ";schemaObjTitle=" + name + ':' + property;
    return details;
}

[[nodiscard]] QByteArray MakeListDetails(QByteArrayView scope, const char* meaning, size_t width)
{
    const QByteArray details = "arrayExtent=1;geoScope=" + scope + ";interpretation=" + meaning + ";isGeomParam=true;podExtent=" + QByteArray::number(static_cast<qulonglong>(width)) + ";podName=float32_t";
    return details;
}

// The corners in the order of the file: faces turn the other way than in other programs.
[[nodiscard]] std::vector<NModelMesh::NCorner> TurnFaces(const NModelMesh& mesh, std::vector<qint32>& counts, std::map<int, std::vector<qint32>>& parts)
{
    constexpr size_t MIN_CORNERS = 3;
    std::vector<NModelMesh::NCorner> corners;
    size_t start = 0;
    for(const NModelMesh::NFace& face : mesh.faces)
    {
        const size_t count = face.end - start;
        if(count >= MIN_CORNERS)
        {
            const auto first = mesh.corners.begin() + static_cast<ptrdiff_t>(start);
            std::reverse_copy(first, first + static_cast<ptrdiff_t>(count), std::back_inserter(corners));
            parts[face.material].push_back(static_cast<qint32>(counts.size()));
            counts.push_back(static_cast<qint32>(count));
        }
        start = face.end;
    }
    return corners;
}

// A list of different values, and the number of one of them for each corner
template <size_t SIZE>
[[nodiscard]] NProperty AddCornerValues(NAlembicBuilder& builder, const QByteArray& name, const char* meaning, std::vector<std::array<float, SIZE>> values, const std::vector<NModelMesh::NCorner>& corners, quint32 NModelMesh::NCorner::* member)
{
    const QByteArray details = MakeListDetails(FOR_CORNERS, meaning, SIZE);
    const quint32 unknown = static_cast<quint32>(values.size());
    const bool hasGaps = std::ranges::find(corners, NModelMesh::NONE, member) != corners.end();
    if(hasGaps)
    {
        values.emplace_back();
    }
    std::vector<quint32> numbers;
    std::ranges::transform(corners, std::back_inserter(numbers), [member, unknown](const NModelMesh::NCorner& corner)
                           {
                               const quint32 number = corner.*member;
                               return number == NModelMesh::NONE ? unknown : number;
                           });
    const NProperty list = builder.AddList(QByteArrayLiteral(".vals"), details, Flatten(values), static_cast<quint32>(SIZE));
    const NProperty indices = builder.AddList(QByteArrayLiteral(".indices"), {}, numbers);
    const NProperty group = builder.AddGroup(name, details, { list, indices });
    return group;
}

[[nodiscard]] std::vector<double> MakeBounds(const std::vector<std::array<float, 3>>& points)
{
    std::array<float, 3> least = points.front();
    std::array<float, 3> most = least;
    for(const std::array<float, 3>& point : points)
    {
        for(size_t axis = 0; axis < point.size(); axis++)
        {
            least[axis] = std::min(least[axis], point[axis]);
            most[axis] = std::max(most[axis], point[axis]);
        }
    }
    std::vector<double> bounds(least.begin(), least.end());
    bounds.insert(bounds.end(), most.begin(), most.end());
    return bounds;
}

[[nodiscard]] NObject AddMesh(NAlembicBuilder& builder, const NModelMesh& mesh, const QByteArray& name, const std::vector<QByteArray>& materials)
{
    static const QByteArray MESH = QByteArrayLiteral("AbcGeom_PolyMesh_v1");
    static const QByteArray PLACE = QByteArrayLiteral("AbcGeom_Xform_v3");
    static const QByteArray PART = QByteArrayLiteral("AbcGeom_FaceSet_v1");
    std::vector<qint32> counts;
    std::map<int, std::vector<qint32>> parts;
    const std::vector<NModelMesh::NCorner> corners = TurnFaces(mesh, counts, parts);
    std::vector<qint32> indices;
    std::ranges::transform(corners, std::back_inserter(indices), [](const NModelMesh::NCorner& corner)
                           {
                               return static_cast<qint32>(corner.point);
                           });
    // Programs crash if the parts of a mesh have none.
    const NProperty bounds = builder.AddValue(QByteArrayLiteral(".selfBnds"), QByteArrayLiteral("interpretation=box"), MakeBounds(mesh.points), NAlembicFile::NNumberKind::DOUBLE);
    std::vector<NProperty> properties{
        bounds,
        builder.AddList(QByteArrayLiteral("P"), QByteArrayLiteral("geoScope=vtx;interpretation=point"), Flatten(mesh.points), VECTOR_SIZE),
        builder.AddList(QByteArrayLiteral(".faceIndices"), {}, indices),
        builder.AddList(QByteArrayLiteral(".faceCounts"), {}, counts),
    };
    if(!mesh.coords.empty())
    {
        properties.push_back(AddCornerValues(builder, QByteArrayLiteral("uv"), "vector", mesh.coords, corners, &NModelMesh::NCorner::coord));
    }
    if(!mesh.normals.empty())
    {
        properties.push_back(AddCornerValues(builder, QByteArrayLiteral("N"), "normal", mesh.normals, corners, &NModelMesh::NCorner::normal));
    }
    if(!mesh.colors.empty())
    {
        const NProperty colors = builder.AddList(QByteArrayLiteral("Cd"), MakeListDetails(FOR_POINTS, "rgb", VECTOR_SIZE), Flatten(mesh.colors), VECTOR_SIZE);
        properties.push_back(builder.AddGroup(QByteArrayLiteral(".arbGeomParams"), {}, { colors }));
    }
    std::vector<NObject> sets;
    for(const auto& [material, faces] : parts)
    {
        if(material != NModelInput::NONE)
        {
            const NProperty list = builder.AddList(QByteArrayLiteral(".faces"), {}, faces);
            const NProperty set = builder.AddGroup(QByteArrayLiteral(".faceset"), MakeSchema(PART, {}), { bounds, list });
            sets.push_back(builder.AddObject(materials[static_cast<size_t>(material)], MakeSchema(PART, QByteArrayLiteral(".faceset")), { set }));
        }
    }
    const NProperty geometry = builder.AddGroup(QByteArrayLiteral(".geom"), MakeSchema(MESH, {}), properties);
    const NObject shape = builder.AddObject(name, MakeSchema(MESH, QByteArrayLiteral(".geom")), { geometry }, sets);
    // Programs expect a place around each shape.
    const NProperty inherits = builder.AddValue(QByteArrayLiteral(".inherits"), {}, std::vector<quint8>{ 1 }, NAlembicFile::NNumberKind::BOOL);
    constexpr quint8 STEP_MATRIX = 3 << 4;
    const NProperty steps = builder.AddValue(QByteArrayLiteral(".ops"), {}, std::vector<quint8>{ STEP_MATRIX }, NAlembicFile::NNumberKind::UINT8);
    const NModelPlace identity;
    const NProperty numbers = builder.AddValue(QByteArrayLiteral(".vals"), {}, std::vector<double>(identity.cells.begin(), identity.cells.end()), NAlembicFile::NNumberKind::DOUBLE);
    const NProperty place = builder.AddGroup(QByteArrayLiteral(".xform"), MakeSchema(PLACE, {}), { inherits, steps, numbers });
    const NObject object = builder.AddObject(name, MakeSchema(PLACE, QByteArrayLiteral(".xform")), { place }, { shape });
    return object;
}

}

QStringList NAlembicWriter::GetSuffixes() const
{
    return { QStringLiteral("abc") };
}

void NAlembicWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    const NModelInput model(job, input);
    NAlembicBuilder builder;
    NModelNames materialNames(false);
    std::vector<QByteArray> materials;
    for(const NModelInput::NMaterial& material : model.GetMaterials())
    {
        materials.push_back(materialNames.Add(QString(material.name).replace(QLatin1Char('/'), QLatin1Char('_'))));
    }
    NModelNames names(false);
    std::vector<NObject> objects;
    for(const NModelInput::NMesh& mesh : model.GetMeshes())
    {
        if(!mesh.shape.points.empty())
        {
            const QByteArray name = names.Add(QString(mesh.name).replace(QLatin1Char('/'), QLatin1Char('_')));
            objects.push_back(AddMesh(builder, mesh.shape, name, materials));
        }
    }
    out.Write(builder.Finish(objects));
}

}
