#include "NIqmWriter.h"

#include "NByteBuilder.h"
#include "NModelInput.h"
#include "NModelText.h"
#include "NPackField.h"

namespace NoAdZip
{

namespace
{

// All texts of the file are in one place.
class NTextList final
{
public:
    [[nodiscard]] quint32 Add(const QString& text)
    {
        const quint32 place = static_cast<quint32>(this->data.size());
        this->data += text.toUtf8() + '\0';
        return place;
    }

    [[nodiscard]] const QByteArray& GetData() const
    {
        return this->data;
    }

private:
    QByteArray data = QByteArray(1, '\0');
};

}

QStringList NIqmWriter::GetSuffixes() const
{
    return { QStringLiteral("iqm") };
}

void NIqmWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    constexpr size_t CORNERS = 3;
    constexpr quint32 VERSION = 2;
    constexpr quint32 HEADER_SIZE = 124;
    constexpr quint32 ARRAY_SIZE = 20;
    constexpr quint32 MESH_SIZE = 24;
    constexpr size_t ALIGNMENT = 4;
    constexpr quint32 UINT8 = 1;
    constexpr quint32 FLOAT = 7;
    const NModelInput model(job, input);
    const std::vector<NModelInput::NMaterial> materials = model.GetAllMaterials();
    const QStringList images = model.WriteImages(out);
    std::vector<std::pair<QString, NModelInput::NPart>> parts = model.MakeAllParts();
    NTextList texts;
    NByteBuilder meshes;
    NByteBuilder points;
    NByteBuilder coords;
    NByteBuilder normals;
    NByteBuilder colors;
    NByteBuilder triangles;
    quint32 pointCount = 0;
    quint32 triangleCount = 0;
    for(auto& [name, part] : parts)
    {
        part.MakeNormals();
        const NModelInput::NMaterial& material = materials[model.GetMaterialNumber(part.material)];
        const QString image = NModelInput::GetImageName(material, images);
        const quint32 ownPoints = static_cast<quint32>(part.points.size());
        const quint32 ownTriangles = static_cast<quint32>(part.triangles.size() / CORNERS);
        meshes.AddLe(texts.Add(name));
        meshes.AddLe(texts.Add(image.isEmpty() ? material.name : image));
        for(const quint32 number : { pointCount, ownPoints, triangleCount, ownTriangles })
        {
            meshes.AddLe(number);
        }
        for(size_t point = 0; point < part.points.size(); point++)
        {
            points.AddFloats(part.points[point]);
            normals.AddFloats(part.normals[point]);
            coords.AddFloats(part.coords.empty() ? std::array<float, 2>{} : std::array{ part.coords[point][0], 1 - part.coords[point][1] });
            const std::array<float, 3> color = part.colors.empty() ? NModelText::ToFloats(material.color) : part.colors[point];
            for(const float channel : { color[0], color[1], color[2], static_cast<float>(material.alpha) })
            {
                constexpr float WHITE = 255;
                colors.AddU8(static_cast<quint8>(std::lround(std::clamp(channel, 0.0F, 1.0F) * WHITE)));
            }
        }
        for(size_t start = 0; start < part.triangles.size(); start += CORNERS)
        {
            // The faces turn the other way than in other programs.
            for(size_t corner = CORNERS; corner > 0; corner--)
            {
                triangles.AddLe(pointCount + part.triangles[start + corner - 1]);
            }
        }
        pointCount = NPackField::Fit<quint32>(quint64{ pointCount } + ownPoints);
        triangleCount = NPackField::Fit<quint32>(quint64{ triangleCount } + ownTriangles);
    }

    struct NArray
    {
        quint32 meaning = 0;
        quint32 kind = 0;
        quint32 size = 0;
        const NByteBuilder* data = nullptr;
    };
    const std::array<NArray, 4> arrays{ NArray{ 0, FLOAT, 3, &points }, NArray{ 1, FLOAT, 2, &coords }, NArray{ 2, FLOAT, 3, &normals }, NArray{ 6, UINT8, 4, &colors } };
    NByteBuilder text;
    text.AddBytes(texts.GetData());
    text.Pad(ALIGNMENT);
    const quint64 meshStart = HEADER_SIZE + text.GetBytes().size();
    const quint64 arrayStart = meshStart + parts.size() * MESH_SIZE;
    quint64 pos = arrayStart + arrays.size() * ARRAY_SIZE;
    NByteBuilder arrayList;
    for(const NArray& array : arrays)
    {
        arrayList.AddLe(array.meaning);
        arrayList.AddLe(quint32{ 0 }); // flags
        arrayList.AddLe(array.kind);
        arrayList.AddLe(array.size);
        arrayList.AddLe(NPackField::Fit<quint32>(pos));
        pos += array.data->GetBytes().size();
    }
    const quint64 triangleStart = pos;
    const quint64 size = triangleStart + triangles.GetBytes().size();

    NByteBuilder header;
    header.AddBytes(QByteArrayLiteral("INTERQUAKEMODEL\0"));
    header.AddLe(VERSION);
    header.AddLe(NPackField::Fit<quint32>(size));
    header.AddLe(quint32{ 0 }); // flags
    header.AddLe(static_cast<quint32>(text.GetBytes().size()));
    header.AddLe(HEADER_SIZE);
    header.AddLe(static_cast<quint32>(parts.size()));
    header.AddLe(static_cast<quint32>(meshStart));
    header.AddLe(static_cast<quint32>(arrays.size()));
    header.AddLe(pointCount);
    header.AddLe(static_cast<quint32>(arrayStart));
    header.AddLe(triangleCount);
    header.AddLe(static_cast<quint32>(triangleStart));
    header.AddBytes(QByteArray(static_cast<qsizetype>(HEADER_SIZE - header.GetBytes().size()), '\0')); // no joints and no movements
    for(const NByteBuilder* const block : { &std::as_const(header), &std::as_const(text), &std::as_const(meshes), &std::as_const(arrayList), &std::as_const(points), &std::as_const(coords), &std::as_const(normals), &std::as_const(colors), &std::as_const(triangles) })
    {
        out.Write(block->GetBytes());
    }
}

}
