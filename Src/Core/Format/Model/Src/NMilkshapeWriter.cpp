#include "NMilkshapeWriter.h"

#include "NByteBuilder.h"
#include "NModelInput.h"
#include "NModelText.h"
#include "NPackField.h"

namespace NoAdZip
{

namespace
{

constexpr size_t CORNERS = 3;
constexpr qsizetype NAME_SIZE = 32;

// A text that can be too long. Only whole letters are left.
[[nodiscard]] QByteArray MakeField(const QString& text, qsizetype size)
{
    QString left = text;
    while(left.toUtf8().size() >= size)
    {
        left.chop(1);
    }
    const QByteArray field = NPackField::Pad(left.toUtf8(), size);
    return field;
}

void AddMaterial(NByteBuilder& out, const NModelInput::NMaterial& material, const QString& image)
{
    constexpr qsizetype PATH_SIZE = 128;
    const std::array<float, 3> color = NModelText::ToFloats(material.color);
    if(image.toUtf8().size() >= PATH_SIZE)
    {
        ThrowUnsupported(image);
    }
    out.AddBytes(MakeField(material.name, NAME_SIZE));
    out.AddFloats(std::array{ 0.2F, 0.2F, 0.2F, 1.0F }); // ambient light
    out.AddFloats(std::array{ color[0], color[1], color[2], 1.0F });
    out.AddFloats(std::array{ 0.0F, 0.0F, 0.0F, 1.0F }); // highlights
    out.AddFloats(std::array{ 0.0F, 0.0F, 0.0F, 1.0F }); // light of its own
    out.AddFloats(std::array{ 0.0F, static_cast<float>(material.alpha) });
    out.AddU8(0); // mode
    out.AddBytes(NPackField::Pad(image.toUtf8(), PATH_SIZE));
    out.AddBytes(NPackField::Pad({}, PATH_SIZE)); // the picture for the alpha
}

}

QStringList NMilkshapeWriter::GetSuffixes() const
{
    return { QStringLiteral("ms3d") };
}

void NMilkshapeWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    constexpr quint32 VERSION = 4;
    constexpr quint8 NO_BONE = 0xFF;
    constexpr quint64 MAX_MATERIALS = 127;
    constexpr float FRAMES_PER_SECOND = 24;
    const NModelInput model(job, input);
    const std::vector<NModelInput::NMaterial> materials = model.GetAllMaterials();
    if(materials.size() > MAX_MATERIALS)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    const QStringList images = model.WriteImages(out);
    std::vector<std::pair<QString, NModelInput::NPart>> parts = model.MakeAllParts();
    NByteBuilder points;
    NByteBuilder triangles;
    NByteBuilder groups;
    size_t pointCount = 0;
    size_t triangleCount = 0;
    for(size_t number = 0; number < parts.size(); number++)
    {
        auto& [name, part] = parts[number];
        part.MakeNormals();
        const size_t size = part.triangles.size() / CORNERS;
        const quint8 group = static_cast<quint8>(number);
        // Everything is counted with 16 bits.
        const quint16 firstPoint = NPackField::Fit<quint16>(pointCount);
        const quint16 firstTriangle = NPackField::Fit<quint16>(triangleCount);
        pointCount = NPackField::Fit<quint16>(pointCount + part.points.size());
        triangleCount = NPackField::Fit<quint16>(triangleCount + size);
        for(const std::array<float, 3>& point : part.points)
        {
            points.AddU8(0); // flags
            points.AddFloats(point);
            points.AddU8(NO_BONE);
            points.AddU8(0); // use count
        }
        for(size_t start = 0; start < part.triangles.size(); start += CORNERS)
        {
            const std::span<const quint32> corners = std::span(part.triangles).subspan(start, CORNERS);
            triangles.AddLe(quint16{ 0 }); // flags
            for(const quint32 corner : corners)
            {
                triangles.AddLe(static_cast<quint16>(firstPoint + corner));
            }
            for(const quint32 corner : corners)
            {
                triangles.AddFloats(part.normals[corner]);
            }
            for(size_t axis = 0; axis < 2; axis++)
            {
                for(const quint32 corner : corners)
                {
                    const float value = part.coords.empty() ? 0.0F : part.coords[corner][axis];
                    triangles.AddFloats(std::array{ axis == 0 ? value : 1 - value });
                }
            }
            triangles.AddU8(1); // smoothing
            triangles.AddU8(group);
        }
        groups.AddU8(0); // flags
        groups.AddBytes(MakeField(name, NAME_SIZE));
        groups.AddLe(static_cast<quint16>(size));
        for(size_t triangle = 0; triangle < size; triangle++)
        {
            groups.AddLe(static_cast<quint16>(firstTriangle + triangle));
        }
        groups.AddU8(static_cast<quint8>(model.GetMaterialNumber(part.material)));
    }
    NByteBuilder file;
    file.AddBytes(QByteArrayLiteral("MS3D000000"));
    file.AddLe(VERSION);
    file.AddLe(static_cast<quint16>(pointCount));
    file.AddBytes(points.GetBytes());
    file.AddLe(static_cast<quint16>(triangleCount));
    file.AddBytes(triangles.GetBytes());
    file.AddLe(NPackField::Fit<quint8>(parts.size()));
    file.AddU8(0); // the other half of the count
    file.AddBytes(groups.GetBytes());
    file.AddLe(static_cast<quint16>(materials.size()));
    for(const NModelInput::NMaterial& material : materials)
    {
        AddMaterial(file, material, NModelInput::GetImageName(material, images));
    }
    file.AddFloats(std::array{ FRAMES_PER_SECOND, 1.0F });
    file.AddLe(quint32{ 1 }); // frames
    file.AddLe(quint16{ 0 }); // joints
    out.Write(file.GetBytes());
}

}
