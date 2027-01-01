#include "NDracoFormat.h"

#include "NDocumentFiles.h"
#include "NModelFiles.h"

namespace NoAdZip
{

namespace
{

[[nodiscard]] std::span<const quint8> GetBytes(const QByteArray& data)
{
    return { reinterpret_cast<const quint8*>(data.constData()), static_cast<size_t>(data.size()) };
}

template <size_t SIZE>
void AddValues(std::vector<std::array<float, SIZE>>& out, const NDracoAttribute& attribute)
{
    for(size_t start = 0; start + attribute.width <= attribute.values.size(); start += attribute.width)
    {
        std::array<float, SIZE> value{};
        std::copy_n(attribute.values.begin() + static_cast<std::ptrdiff_t>(start), std::min(SIZE, attribute.width), value.begin());
        out.push_back(value);
    }
}

}

QStringList NDracoFormat::GetSuffixes() const
{
    return { QStringLiteral("drc") };
}

bool NDracoFormat::IsMatch(const NFileReader& file) const
{
    constexpr size_t HEAD_SIZE = 5;
    const bool isMatch = NDracoBlock::IsMatch(GetBytes(file.Peek(0, HEAD_SIZE)));
    return isMatch;
}

NArchiveReaderPtr NDracoFormat::Open(const NFileReaderPtr& file) const
{
    auto reader = std::make_unique<NPackedReader>();
    NModelFiles files(*reader);
    files.AddMesh(QStringLiteral("model"), [file]
                  {
                      const QByteArray data = NDocumentFiles::Read(*file);
                      const std::vector<NDracoAttribute> attributes = NDracoBlock::Decode(GetBytes(data));
                      const auto find = [&attributes](NDracoAttribute::NKind kind)
                      {
                          const auto found = std::ranges::find(attributes, kind, &NDracoAttribute::kind);
                          return found == attributes.end() ? nullptr : &*found;
                      };
                      const auto mesh = std::make_shared<NModelMesh>();
                      Append(*mesh, { find(NDracoAttribute::NKind::POSITION), find(NDracoAttribute::NKind::NORMAL), find(NDracoAttribute::NKind::TEXTURE), find(NDracoAttribute::NKind::COLOR) }, -1);
                      return mesh;
                  });
    return reader;
}

void NDracoFormat::Append(NModelMesh& mesh, const NParts& parts, int material)
{
    if(parts.points == nullptr || parts.points->width != 3)
    {
        ThrowDamaged();
    }
    const quint32 firstPoint = static_cast<quint32>(mesh.points.size());
    const quint32 firstCoord = static_cast<quint32>(mesh.coords.size());
    const quint32 firstNormal = static_cast<quint32>(mesh.normals.size());
    AddValues(mesh.points, *parts.points);
    if(parts.normals != nullptr)
    {
        AddValues(mesh.normals, *parts.normals);
    }
    if(parts.coords != nullptr)
    {
        AddValues(mesh.coords, *parts.coords);
    }
    std::vector<std::array<float, 3>> colors;
    if(parts.colors != nullptr)
    {
        AddValues(colors, *parts.colors);
        mesh.colors.resize(mesh.points.size(), { 1, 1, 1 });
    }
    const std::vector<quint32>& corners = parts.points->corners;
    for(size_t corner = 0; corner < corners.size(); corner++)
    {
        NModelMesh::NCorner added{ firstPoint + corners[corner], NModelMesh::NONE, NModelMesh::NONE };
        if(parts.coords != nullptr)
        {
            added.coord = firstCoord + parts.coords->corners[corner];
        }
        if(parts.normals != nullptr)
        {
            added.normal = firstNormal + parts.normals->corners[corner];
        }
        if(parts.colors != nullptr && added.point < mesh.colors.size() && parts.colors->corners[corner] < colors.size())
        {
            mesh.colors[added.point] = colors[parts.colors->corners[corner]];
        }
        mesh.corners.push_back(added);
        if(corner % 3 == 2)
        {
            mesh.EndFace(material);
        }
    }
}

}
