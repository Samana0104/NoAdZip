#include "NRhinoWriter.h"

#include <QUuid>

#include "NArchiveError.h"
#include "NModelInput.h"
#include "NModelText.h"
#include "NRhinoChunk.h"

namespace NoAdZip
{

namespace
{

constexpr std::array<quint8, 4> WHITE{ 0xFF, 0xFF, 0xFF, 0 };
constexpr float MAX_COLOR = 255;

constexpr QByteArrayView MATERIAL_CLASS("\xBC\xDB\xB5\x60\x60\xE6\xD3\x11\xBF\xE4\x00\x10\x83\x01\x22\xF0", 16);
constexpr QByteArrayView LAYER_CLASS("\x13\x98\x80\x95\x85\xE9\xD3\x11\xBF\xE5\x00\x10\x83\x01\x22\xF0", 16);
constexpr QByteArrayView MESH_CLASS("\xE4\xD4\xD7\x4E\x47\xE9\xD3\x11\xBF\xE5\x00\x10\x83\x01\x22\xF0", 16);

[[nodiscard]] QByteArray MakeId()
{
    const QByteArray id = QUuid::createUuid().toRfc4122();
    return id;
}

[[nodiscard]] std::array<quint8, 4> ToBytes(const std::array<float, 3>& color)
{
    std::array<quint8, 4> bytes{};
    for(size_t part = 0; part < color.size(); part++)
    {
        bytes[part] = static_cast<quint8>(std::lround(std::clamp(color[part], 0.0F, 1.0F) * MAX_COLOR));
    }
    return bytes;
}

void AddZeros(NRhinoChunk& chunk, qsizetype count)
{
    chunk.AddBytes(QByteArray(count, '\0'));
}

[[nodiscard]] NRhinoChunk MakeSettings()
{
    constexpr quint32 UNITS_VERSION = 102;
    constexpr quint32 METERS = 4;
    constexpr double DISTANCE_TOLERANCE = 0.001;
    constexpr double ANGLE_TOLERANCE = std::numbers::pi / 180;
    constexpr quint32 DIGITS = 3;
    NRhinoChunk units(NRhinoChunk::UNITS);
    units.Add(UNITS_VERSION);
    units.Add(METERS);
    units.Add(DISTANCE_TOLERANCE);
    units.Add(ANGLE_TOLERANCE);
    units.Add(DISTANCE_TOLERANCE); // relative
    units.Add(quint32{ 0 });
    units.Add(DIGITS);
    units.Add(1.0);
    AddZeros(units, sizeof(quint32)); // no name for the unit
    NRhinoChunk table(NRhinoChunk::TABLE_SETTINGS);
    table.AddChunk(units);
    table.AddValue(NRhinoChunk::TABLE_END, 0);
    return table;
}

// The layouts of the next ones are from version 2 of the format. The fields that this app does not use have their usual values.
[[nodiscard]] NRhinoChunk MakeMaterial(const NModelInput::NMaterial& material, quint32 number, const QString& image)
{
    constexpr quint8 VERSION = 0x11;
    constexpr quint32 IS_VISIBLE = 0x02000101;
    NRhinoChunk data(NRhinoChunk::CLASS_DATA);
    data.Add(VERSION);
    AddZeros(data, sizeof(quint32)); // the light from around
    data.AddBytes(ToBytes(NModelText::ToFloats(material.color)));
    AddZeros(data, sizeof(quint32)); // its own light
    data.AddBytes(WHITE);            // reflections
    data.Add(0.0);
    data.Add(1 - material.alpha);
    data.Add(IS_VISIBLE);
    AddZeros(data, 16);
    data.Add(1.0);
    data.AddText(image);
    data.Add(quint32{ !image.isEmpty() });
    AddZeros(data, 16);
    data.Add(1.0);
    AddZeros(data, 12);
    data.Add(number);
    AddZeros(data, 20);
    data.AddText(material.name);
    data.AddBytes(MakeId());
    data.AddBytes(WHITE);
    data.AddBytes(WHITE);
    data.Add(1.0);
    return data;
}

[[nodiscard]] NRhinoChunk MakeLayer()
{
    constexpr quint8 VERSION = 0x1F;
    constexpr quint32 NOTHING = 0xFFFFFFFF;
    NRhinoChunk data(NRhinoChunk::CLASS_DATA);
    data.Add(VERSION);
    AddZeros(data, 8);
    data.Add(NOTHING);
    data.Add(NOTHING); // no material
    AddZeros(data, 20);
    data.Add(1.0);
    data.AddText(QStringLiteral("Default"));
    data.Add(quint8{ 1 }); // visible
    data.Add(NOTHING);
    data.Add(NOTHING);
    AddZeros(data, 9);
    data.AddBytes(MakeId());
    AddZeros(data, 16);
    data.Add(quint8{ 1 });
    NRhinoChunk details(NRhinoChunk::DETAILS);
    details.Add(quint32{ 1 });
    AddZeros(details, 8);
    data.AddChunk(details);
    AddZeros(data, 17);
    return data;
}

template <size_t SIZE>
void AddVectors(NRhinoChunk& chunk, const std::vector<std::array<float, SIZE>>& vectors)
{
    NByteBuilder data;
    for(const std::array<float, SIZE>& vector : vectors)
    {
        data.AddFloats(vector);
    }
    chunk.AddBuffer(data.GetBytes());
}

[[nodiscard]] NRhinoChunk MakeMesh(const NModelInput::NPart& part)
{
    constexpr quint8 VERSION = 0x35;
    constexpr double UNKNOWN = -1.23432101234321e+308;
    constexpr int UNKNOWN_COUNT = 8;
    constexpr quint32 IS_CLOSED_UNKNOWN = 0xFFFFFFFF;
    constexpr qsizetype SETTINGS_COUNT = 5;
    constexpr size_t CORNERS = 3;
    constexpr int MATRIX_SIDE = 4;
    NRhinoChunk data(NRhinoChunk::CLASS_DATA);
    data.Add(VERSION);
    data.Add(static_cast<quint32>(part.points.size()));
    data.Add(static_cast<quint32>(part.triangles.size() / CORNERS));
    for(int number = 0; number < UNKNOWN_COUNT; number++)
    {
        data.Add(UNKNOWN); // which part of a surface and of a picture this is
    }
    AddZeros(data, 2 * sizeof(double));
    // Boxes around the normals, the points, and the places in the picture. They are inside out, so that programs make new ones.
    for(const size_t size : { 3, 3, 2 })
    {
        for(const float side : { 1.0F, -1.0F })
        {
            for(size_t axis = 0; axis < size; axis++)
            {
                data.Add(side);
            }
        }
    }
    data.Add(IS_CLOSED_UNKNOWN);
    AddZeros(data, SETTINGS_COUNT);

    const quint32 indexSize = part.points.size() <= std::numeric_limits<quint8>::max() ? sizeof(quint8) : part.points.size() <= std::numeric_limits<quint16>::max() ? sizeof(quint16)
                                                                                                                                                                    : sizeof(quint32);
    data.Add(indexSize);
    NByteBuilder faces;
    for(size_t corner = 0; corner < part.triangles.size(); corner++)
    {
        // Triangles are squares whose last corner is there twice.
        const int count = corner % CORNERS == CORNERS - 1 ? 2 : 1;
        for(int copy = 0; copy < count; copy++)
        {
            NByteBuilder number;
            number.AddLe(part.triangles[corner]);
            faces.AddBytes(std::span(number.GetBytes()).first(indexSize));
        }
    }
    data.AddBytes(faces.GetBytes());
    AddVectors(data, part.points);
    AddVectors(data, part.normals);
    AddVectors(data, part.coords);
    data.AddBuffer({}); // the curvature
    NByteBuilder colors;
    for(const std::array<float, 3>& color : part.colors)
    {
        colors.AddBytes(ToBytes(color));
    }
    data.AddBuffer(colors.GetBytes());

    AddZeros(data, 24);
    NRhinoChunk mapping(NRhinoChunk::DETAILS);
    mapping.Add(quint32{ 1 });
    mapping.Add(quint32{ 1 });
    AddZeros(mapping, 20);
    for(int cell = 0; cell < MATRIX_SIDE * MATRIX_SIDE; cell++)
    {
        mapping.Add(cell % (MATRIX_SIDE + 1) == 0 ? 1.0 : 0.0);
    }
    AddZeros(mapping, sizeof(quint32));
    data.AddChunk(mapping);
    AddZeros(data, 3);
    return data;
}

[[nodiscard]] NRhinoChunk MakeAttributes(const QString& name, quint32 material)
{
    constexpr quint8 VERSION = 0x18;
    constexpr quint32 NOTHING = 0xFFFFFFFF;
    constexpr quint32 IS_VISIBLE = 0x01000000;
    NRhinoChunk data(NRhinoChunk::ATTRIBUTES);
    data.Add(VERSION);
    data.AddBytes(MakeId());
    AddZeros(data, sizeof(quint32)); // the layer
    data.Add(material);
    AddZeros(data, 16);
    data.Add(1.0);
    data.Add(quint32{ 1 });
    data.Add(IS_VISIBLE);
    data.AddText(name);
    AddZeros(data, 8);
    data.Add(quint8{ 1 });
    AddZeros(data, 22);
    data.Add(NOTHING);
    AddZeros(data, 5);
    NRhinoChunk details(NRhinoChunk::DETAILS);
    details.Add(quint32{ 1 });
    details.Add(quint32{ 3 });
    AddZeros(details, 8);
    details.AddBytes(QByteArray("\x01\x01\x00", 3)); // the material of the object, and not the one of the layer
    data.AddChunk(details);
    return data;
}

}

QStringList NRhinoWriter::GetSuffixes() const
{
    return { QStringLiteral("3dm") };
}

void NRhinoWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    constexpr qsizetype VERSION_SIZE = 8;
    constexpr quint32 LIBRARY_VERSION = 202612089;
    constexpr quint32 MESH_KIND = 32;
    const NModelInput model(job, input);
    NRhinoChunk file(0); // only collects the tables
    NRhinoChunk start(NRhinoChunk::START);
    start.AddBytes(QByteArray("NoAdZip\n\x1A\0", 10)); // shown when the file is printed as text
    file.AddChunk(start);
    NRhinoChunk properties(NRhinoChunk::TABLE_PROPERTIES);
    properties.AddValue(NRhinoChunk::LIBRARY_VERSION, LIBRARY_VERSION);
    properties.AddValue(NRhinoChunk::TABLE_END, 0);
    file.AddChunk(properties);
    file.AddChunk(MakeSettings());
    const auto addEmpty = [&file](quint32 code)
    {
        NRhinoChunk table(code);
        table.AddValue(NRhinoChunk::TABLE_END, 0);
        file.AddChunk(table);
    };
    addEmpty(NRhinoChunk::TABLE_BITMAPS);

    const QStringList images = model.WriteImages(out);
    const std::vector<NModelInput::NMaterial> list = model.GetAllMaterials();
    NRhinoChunk materials(NRhinoChunk::TABLE_MATERIALS);
    for(size_t number = 0; number < list.size(); number++)
    {
        NRhinoChunk material(NRhinoChunk::MATERIAL);
        material.AddObject(MATERIAL_CLASS.toByteArray(), MakeMaterial(list[number], static_cast<quint32>(number), NModelInput::GetImageName(list[number], images)));
        materials.AddChunk(material);
    }
    materials.AddValue(NRhinoChunk::TABLE_END, 0);
    file.AddChunk(materials);

    NRhinoChunk layers(NRhinoChunk::TABLE_LAYERS);
    NRhinoChunk layer(NRhinoChunk::LAYER);
    layer.AddObject(LAYER_CLASS.toByteArray(), MakeLayer());
    layers.AddChunk(layer);
    layers.AddValue(NRhinoChunk::TABLE_END, 0);
    file.AddChunk(layers);
    addEmpty(NRhinoChunk::TABLE_GROUPS);
    addEmpty(NRhinoChunk::TABLE_LIGHTS);

    NRhinoChunk objects(NRhinoChunk::TABLE_OBJECTS);
    for(const auto& [name, part] : model.MakeAllParts())
    {
        NRhinoChunk object(NRhinoChunk::OBJECT);
        object.AddValue(NRhinoChunk::OBJECT_KIND, MESH_KIND);
        object.AddObject(MESH_CLASS.toByteArray(), MakeMesh(part));
        object.AddChunk(MakeAttributes(name, static_cast<quint32>(model.GetMaterialNumber(part.material))));
        object.AddValue(NRhinoChunk::OBJECT_END, 0);
        objects.AddChunk(object);
    }
    objects.AddValue(NRhinoChunk::TABLE_END, 0);
    file.AddChunk(objects);

    out.Write(QByteArrayLiteral("3D Geometry File Format ") + QByteArrayLiteral("2").rightJustified(VERSION_SIZE, ' '));
    out.Write(file.GetContent());
    NRhinoChunk end(NRhinoChunk::FILE_END);
    constexpr quint64 END_SIZE = 3 * sizeof(quint32);
    const quint64 size = out.GetPos() + END_SIZE;
    if(size > std::numeric_limits<quint32>::max())
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    end.Add(static_cast<quint32>(size));
    out.Write(end.Finish());
}

}
