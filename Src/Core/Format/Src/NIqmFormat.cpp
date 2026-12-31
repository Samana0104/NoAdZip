#include "NIqmFormat.h"

#include <QFloat16>

#include "NByteParser.h"
#include "NDocumentFiles.h"
#include "NGamePack.h"
#include "NModelFiles.h"
#include "NNameDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr QByteArrayView MAGIC("INTERQUAKEMODEL\0", 16);
constexpr quint32 VERSION = 2;

struct NList
{
    quint32 count = 0;
    quint32 offset = 0;
};

[[nodiscard]] NByteParser OpenList(const QByteArray& data, const NList& list, quint64 itemSize)
{
    NByteParser parser(data);
    parser.Seek(list.offset);
    NGamePack::CheckCount(list.count, itemSize, parser.GetLeft());
    return parser;
}

// The numbers of all points, one after another
[[nodiscard]] std::vector<float> ReadNumbers(const QByteArray& data, quint32 kind, quint32 size, const NList& list)
{
    constexpr quint32 UINT8 = 1;
    constexpr quint32 HALF = 6;
    constexpr quint32 FLOAT = 7;
    constexpr quint32 MAX_SIZE = 16;
    const quint64 numberSize = kind == UINT8 ? 1 : kind == HALF ? sizeof(quint16)
                                                                : sizeof(float);
    std::vector<float> numbers;
    if((kind != UINT8 && kind != HALF && kind != FLOAT) || size > MAX_SIZE)
    {
        return numbers;
    }
    NByteParser parser = OpenList(data, list, numberSize * size);
    numbers.resize(size_t{ list.count } * size);
    for(float& number : numbers)
    {
        number = kind == UINT8 ? static_cast<float>(parser.ReadU8()) / std::numeric_limits<quint8>::max() : kind == HALF ? static_cast<float>(std::bit_cast<qfloat16>(parser.ReadLe16()))
                                                                                                                         : std::bit_cast<float>(parser.ReadLe32());
    }
    return numbers;
}

template <size_t SIZE>
[[nodiscard]] std::vector<std::array<float, SIZE>> Group(const std::vector<float>& numbers, quint32 step)
{
    std::vector<std::array<float, SIZE>> groups;
    for(size_t start = 0; step >= SIZE && start + step <= numbers.size(); start += step)
    {
        std::array<float, SIZE> group{};
        std::copy_n(numbers.begin() + static_cast<ptrdiff_t>(start), SIZE, group.begin());
        groups.push_back(group);
    }
    return groups;
}

}

QStringList NIqmFormat::GetSuffixes() const
{
    return { QStringLiteral("iqm") };
}

bool NIqmFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = file.Peek(0, MAGIC.size()) == MAGIC;
    return isMatch;
}

NArchiveReaderPtr NIqmFormat::Open(const NFileReaderPtr& file) const
{
    const QByteArray data = NDocumentFiles::Read(*file);
    NByteParser header(data);
    header.Skip(MAGIC.size());
    if(header.ReadLe32() != VERSION)
    {
        ThrowUnsupported(QStringLiteral("IQM"));
    }
    header.Skip(sizeof(quint32) * 2); // the size of the file, and flags
    const auto readList = [&header]
    {
        const quint32 count = header.ReadLe32();
        return NList{ count, header.ReadLe32() };
    };
    const NList texts = readList();
    const NList meshes = readList();
    const quint32 arrayCount = header.ReadLe32();
    const quint32 pointCount = header.ReadLe32();
    const NList arrays{ arrayCount, header.ReadLe32() };
    const NList triangles = readList();

    NModelMesh all;
    constexpr quint64 ARRAY_SIZE = 20;
    NByteParser arrayParser = OpenList(data, arrays, ARRAY_SIZE);
    for(quint32 number = 0; number < arrays.count; number++)
    {
        constexpr quint32 POSITION = 0;
        constexpr quint32 COORD = 1;
        constexpr quint32 NORMAL = 2;
        constexpr quint32 COLOR = 6;
        const quint32 meaning = arrayParser.ReadLe32();
        arrayParser.Skip(sizeof(quint32)); // flags
        const quint32 kind = arrayParser.ReadLe32();
        const quint32 size = arrayParser.ReadLe32();
        const NList list{ pointCount, arrayParser.ReadLe32() };
        if(meaning == POSITION)
        {
            all.points = Group<3>(ReadNumbers(data, kind, size, list), size);
        }
        else if(meaning == COORD)
        {
            all.coords = Group<2>(ReadNumbers(data, kind, size, list), size);
        }
        else if(meaning == NORMAL)
        {
            all.normals = Group<3>(ReadNumbers(data, kind, size, list), size);
        }
        else if(meaning == COLOR)
        {
            all.colors = Group<3>(ReadNumbers(data, kind, size, list), size);
        }
    }
    for(std::array<float, 2>& coord : all.coords)
    {
        coord[1] = 1 - coord[1];
    }

    const auto readText = [&data, &texts](quint32 offset)
    {
        NByteParser parser(data);
        parser.Seek(quint64{ texts.offset } + offset);
        const QString text = NNameDecoder::Decode(parser.ReadCString());
        return text;
    };
    auto reader = std::make_unique<NPackedReader>();
    NModelFiles files(*reader);
    constexpr quint64 MESH_SIZE = 24;
    constexpr quint64 TRIANGLE_SIZE = 12;
    NByteParser meshParser = OpenList(data, meshes, MESH_SIZE);
    static_cast<void>(OpenList(data, triangles, TRIANGLE_SIZE));
    quint64 total = 0;
    for(quint32 number = 0; number < meshes.count; number++)
    {
        const QString name = readText(meshParser.ReadLe32());
        NModelMaterial material;
        material.name = readText(meshParser.ReadLe32());
        material.texture = material.name;
        const quint32 firstPoint = meshParser.ReadLe32();
        const quint32 ownPoints = meshParser.ReadLe32();
        const quint32 firstTriangle = meshParser.ReadLe32();
        const quint32 ownTriangles = meshParser.ReadLe32();
        total += quint64{ ownPoints } + ownTriangles;
        if(firstPoint > all.points.size() || ownPoints > all.points.size() - firstPoint || firstTriangle > triangles.count || ownTriangles > triangles.count - firstTriangle || total > NModelFiles::MAX_POINTS)
        {
            ThrowDamaged();
        }
        NModelMesh mesh;
        const auto copy = [firstPoint, ownPoints, &all](const auto& from, auto& to)
        {
            if(from.size() == all.points.size())
            {
                to.assign(from.begin() + firstPoint, from.begin() + firstPoint + ownPoints);
            }
        };
        copy(all.points, mesh.points);
        copy(all.coords, mesh.coords);
        copy(all.normals, mesh.normals);
        copy(all.colors, mesh.colors);
        const int materialNumber = files.AddMaterial(std::move(material));
        NByteParser parser(data);
        parser.Seek(triangles.offset + firstTriangle * TRIANGLE_SIZE);
        for(quint32 triangle = 0; triangle < ownTriangles; triangle++)
        {
            std::array<quint32, 3> points{ parser.ReadLe32(), parser.ReadLe32(), parser.ReadLe32() };
            std::ranges::reverse(points); // the faces turn the other way than in other programs
            for(const quint32 point : points)
            {
                if(point < firstPoint || point - firstPoint >= ownPoints)
                {
                    ThrowDamaged();
                }
                const quint32 index = point - firstPoint;
                mesh.corners.push_back({ index, index, index });
            }
            mesh.EndFace(materialNumber);
        }
        files.AddMesh(name, std::move(mesh));
    }
    files.Finish();
    return reader;
}

}
