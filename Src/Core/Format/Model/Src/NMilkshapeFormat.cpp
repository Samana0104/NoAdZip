#include "NMilkshapeFormat.h"

#include "NByteParser.h"
#include "NDocumentFiles.h"
#include "NGamePack.h"
#include "NModelFiles.h"
#include "NNameDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr QByteArrayView MAGIC("MS3D000000");
constexpr quint64 NAME_SIZE = 32;
constexpr size_t CORNERS = 3;

[[nodiscard]] float ReadFloat(NByteParser& parser)
{
    return std::bit_cast<float>(parser.ReadLe32());
}

struct NTriangle
{
    std::array<NModelMesh::NCorner, CORNERS> corners;
};

[[nodiscard]] QString ReadText(NByteParser& parser, quint64 size)
{
    const QString text = NNameDecoder::Decode(NGamePack::ReadName(parser, size));
    return text;
}

}

QStringList NMilkshapeFormat::GetSuffixes() const
{
    return { QStringLiteral("ms3d") };
}

bool NMilkshapeFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = file.Peek(0, MAGIC.size()) == MAGIC;
    return isMatch;
}

NArchiveReaderPtr NMilkshapeFormat::Open(const NFileReaderPtr& file) const
{
    NByteParser parser(NDocumentFiles::Read(*file));
    parser.Skip(MAGIC.size() + sizeof(quint32)); // the version

    NModelMesh all;
    all.points.resize(parser.ReadLe16());
    for(std::array<float, 3>& point : all.points)
    {
        parser.Skip(1); // flags
        point = { ReadFloat(parser), ReadFloat(parser), ReadFloat(parser) };
        parser.Skip(2); // bone and use count
    }
    std::vector<NTriangle> triangles(parser.ReadLe16());
    for(NTriangle& triangle : triangles)
    {
        parser.Skip(sizeof(quint16)); // flags
        for(NModelMesh::NCorner& corner : triangle.corners)
        {
            corner.point = parser.ReadLe16();
            corner.coord = static_cast<quint32>(all.coords.size() + static_cast<size_t>(&corner - triangle.corners.data()));
            corner.normal = corner.coord;
        }
        for(size_t corner = 0; corner < CORNERS; corner++)
        {
            all.normals.push_back({ ReadFloat(parser), ReadFloat(parser), ReadFloat(parser) });
        }
        const std::array<float, CORNERS> across{ ReadFloat(parser), ReadFloat(parser), ReadFloat(parser) };
        for(size_t corner = 0; corner < CORNERS; corner++)
        {
            all.coords.push_back({ across[corner], 1 - ReadFloat(parser) });
        }
        parser.Skip(2); // smoothing and group
    }

    auto reader = std::make_unique<NPackedReader>();
    NModelFiles files(*reader);
    const quint16 groupCount = parser.ReadLe16();
    size_t left = triangles.size(); // each triangle is in one group only
    for(quint16 group = 0; group < groupCount; group++)
    {
        parser.Skip(1); // flags
        const QString name = ReadText(parser, NAME_SIZE);
        // Each group takes only the points that it needs.
        NModelMesh mesh;
        QHash<quint32, quint32> points;
        const quint16 count = parser.ReadLe16();
        if(count > left)
        {
            ThrowDamaged();
        }
        left -= count;
        for(quint16 number = 0; number < count; number++)
        {
            const quint16 index = parser.ReadLe16();
            if(index >= triangles.size())
            {
                ThrowDamaged();
            }
            for(NModelMesh::NCorner corner : triangles[index].corners)
            {
                if(corner.point >= all.points.size())
                {
                    ThrowDamaged();
                }
                if(!points.contains(corner.point))
                {
                    points.insert(corner.point, static_cast<quint32>(mesh.points.size()));
                    mesh.points.push_back(all.points[corner.point]);
                }
                const size_t place = mesh.coords.size();
                mesh.coords.push_back(all.coords[corner.coord]);
                mesh.normals.push_back(all.normals[corner.normal]);
                corner = { points.value(corner.point), static_cast<quint32>(place), static_cast<quint32>(place) };
                mesh.corners.push_back(corner);
            }
            mesh.EndFace();
        }
        const int material = static_cast<qint8>(parser.ReadU8());
        for(NModelMesh::NFace& face : mesh.faces)
        {
            face.material = material;
        }
        files.AddMesh(name, std::move(mesh));
    }

    const quint16 materialCount = parser.ReadLe16();
    for(quint16 number = 0; number < materialCount; number++)
    {
        constexpr quint64 COLOR_SIZE = 16;
        constexpr quint64 PATH_SIZE = 128;
        NModelMaterial material;
        material.name = ReadText(parser, NAME_SIZE);
        parser.Skip(COLOR_SIZE); // ambient
        material.color = { ReadFloat(parser), ReadFloat(parser), ReadFloat(parser) };
        parser.Skip(sizeof(float) + COLOR_SIZE * 2 + sizeof(float)); // alpha, specular, emissive, shininess
        material.alpha = ReadFloat(parser);
        parser.Skip(1); // mode
        material.texture = ReadText(parser, PATH_SIZE);
        parser.Skip(PATH_SIZE); // the picture for the alpha
        files.AddMaterial(std::move(material));
    }
    files.Finish();
    return reader;
}

}
