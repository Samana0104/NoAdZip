#include "NPlyWriter.h"

#include "NByteBuilder.h"
#include "NModelInput.h"

namespace NoAdZip
{

QStringList NPlyWriter::GetSuffixes() const
{
    return { QStringLiteral("ply") };
}

void NPlyWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    constexpr quint8 CORNERS = 3;
    constexpr float WHITE = 255;
    const NModelInput model(job, input);
    const std::vector<NModelInput::NMaterial> materials = model.GetAllMaterials();
    // All shapes become one. The colors of the materials go to the points.
    std::vector<NModelInput::NPart> parts;
    size_t pointCount = 0;
    size_t faceCount = 0;
    for(auto& [name, part] : model.MakeAllParts())
    {
        pointCount += part.points.size();
        faceCount += part.triangles.size() / CORNERS;
        parts.push_back(std::move(part));
    }
    const bool hasNormals = std::ranges::none_of(parts, [](const NModelInput::NPart& part)
                                                 {
                                                     return part.normals.empty();
                                                 });
    const bool hasCoords = std::ranges::any_of(parts, [](const NModelInput::NPart& part)
                                               {
                                                   return !part.coords.empty();
                                               });
    const bool hasColors = !model.GetMaterials().empty() || std::ranges::any_of(parts, [](const NModelInput::NPart& part)
                                                                                {
                                                                                    return !part.colors.empty();
                                                                                });
    QByteArray head = QByteArrayLiteral("ply\nformat binary_little_endian 1.0\ncomment made by NoAdZip\n");
    for(const QString& image : model.WriteImages(out))
    {
        head += "comment TextureFile " + image.toUtf8() + '\n';
    }
    head += "element vertex " + QByteArray::number(static_cast<qulonglong>(pointCount)) + "\nproperty float x\nproperty float y\nproperty float z\n";
    head += hasNormals ? "property float nx\nproperty float ny\nproperty float nz\n" : "";
    head += hasCoords ? "property float s\nproperty float t\n" : "";
    head += hasColors ? "property uchar red\nproperty uchar green\nproperty uchar blue\n" : "";
    head += "element face " + QByteArray::number(static_cast<qulonglong>(faceCount)) + "\nproperty list uchar uint vertex_indices\nend_header\n";
    out.Write(head);

    NByteBuilder data;
    const auto add = [&data](std::span<const float> numbers)
    {
        for(const float number : numbers)
        {
            data.AddLe(std::bit_cast<quint32>(number));
        }
    };
    for(const NModelInput::NPart& part : parts)
    {
        const std::array<double, 3>& color = materials[model.GetMaterialNumber(part.material)].color;
        for(size_t point = 0; point < part.points.size(); point++)
        {
            add(part.points[point]);
            add(hasNormals ? std::span<const float>(part.normals[point]) : std::span<const float>());
            if(hasCoords)
            {
                add(part.coords.empty() ? std::array<float, 2>{} : part.coords[point]);
            }
            for(size_t channel = 0; hasColors && channel < color.size(); channel++)
            {
                const float value = part.colors.empty() ? static_cast<float>(color[channel]) : part.colors[point][channel];
                data.AddU8(static_cast<quint8>(std::lround(std::clamp(value, 0.0F, 1.0F) * WHITE)));
            }
        }
    }
    quint32 start = 0;
    for(const NModelInput::NPart& part : parts)
    {
        for(size_t corner = 0; corner < part.triangles.size(); corner++)
        {
            if(corner % CORNERS == 0)
            {
                data.AddU8(CORNERS);
            }
            data.AddLe(start + part.triangles[corner]);
        }
        start += static_cast<quint32>(part.points.size());
    }
    out.Write(data.GetBytes());
}

}
