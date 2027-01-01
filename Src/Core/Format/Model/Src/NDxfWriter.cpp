#include "NDxfWriter.h"

#include "NArchiveError.h"
#include "NModelInput.h"
#include "NModelNames.h"
#include "NModelText.h"

namespace NoAdZip
{

namespace
{

using NColor = std::array<double, 3>;

constexpr int FIRST_COLOR = 10; // The ones before it depend on the background.
constexpr int COLOR_COUNT = 256;

// AutoCAD only has numbers for colors: 24 hues with 5 shades that are full or pale, and some grays at the end.
[[nodiscard]] NColor GetColor(int number)
{
    constexpr int FIRST_GRAY = 250;
    constexpr int HUE_SIZE = 10;
    constexpr double HUES_PER_PART = 4; // of the 6 parts of the circle
    constexpr std::array<double, 5> SHADES{ 1, 0.65, 0.5, 0.3, 0.15 };
    constexpr std::array<double, 6> GRAYS{ 0.2, 0.36, 0.52, 0.68, 0.84, 1 };
    if(number >= FIRST_GRAY)
    {
        const double gray = GRAYS[static_cast<size_t>(number - FIRST_GRAY)];
        return { gray, gray, gray };
    }
    const double hue = (number - FIRST_COLOR) / HUE_SIZE / HUES_PER_PART;
    const double shade = SHADES[static_cast<size_t>(number % HUE_SIZE / 2)];
    const double pale = number % 2 == 0 ? 0 : 0.5;
    NColor color{};
    constexpr double CIRCLE = 6;
    for(size_t part = 0; part < color.size(); part++)
    {
        const double distance = std::abs(std::remainder(hue - static_cast<double>(part) * 2, CIRCLE));
        color[part] = shade * (pale + (1 - pale) * std::clamp(2 - distance, 0.0, 1.0));
    }
    return color;
}

[[nodiscard]] int FindColor(const NColor& wanted)
{
    int best = FIRST_COLOR;
    double least = std::numeric_limits<double>::max();
    for(int number = FIRST_COLOR; number < COLOR_COUNT; number++)
    {
        const NColor color = GetColor(number);
        const double distance = std::hypot(color[0] - wanted[0], color[1] - wanted[1], color[2] - wanted[2]);
        if(distance < least)
        {
            least = distance;
            best = number;
        }
    }
    return best;
}

void Add(QByteArray& text, int code, const QByteArray& value)
{
    text += QByteArray::number(code) + '\n' + value + '\n';
}

}

QStringList NDxfWriter::GetSuffixes() const
{
    return { QStringLiteral("dxf") };
}

void NDxfWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    constexpr int KIND = 0;
    constexpr int NAME = 2;
    constexpr int LAYER = 8;
    constexpr int PLACE = 10; // one more for each corner, and ten more for each axis
    constexpr int COLOR = 62;
    constexpr int COUNT = 70;
    const NModelInput model(job, input);
    std::vector<QByteArray> colors;
    for(const NModelInput::NMaterial& material : model.GetAllMaterials())
    {
        colors.push_back(QByteArray::number(FindColor(material.color)));
    }
    QByteArray layers;
    QByteArray shapes;
    NModelNames names;
    for(const NModelInput::NMesh& mesh : model.GetMeshes())
    {
        const QByteArray layer = names.Add(mesh.name).toUpper();
        Add(layers, KIND, "LAYER");
        Add(layers, NAME, layer);
        Add(layers, COUNT, "0");
        Add(layers, COLOR, "7");
        Add(layers, 6, "CONTINUOUS");
        NModelInput::ForEachTriangle(mesh.shape, [&](const std::array<NModelMesh::NCorner, 3>& corners, int material)
                                     {
                                         Add(shapes, KIND, "3DFACE");
                                         Add(shapes, LAYER, layer);
                                         Add(shapes, COLOR, colors[model.GetMaterialNumber(material)]);
                                         for(int corner = 0; corner < 4; corner++)
                                         {
                                             // Triangles have the last corner twice.
                                             const std::array<float, 3>& point = mesh.shape.points[corners[static_cast<size_t>(std::min(corner, 2))].point];
                                             for(int axis = 0; axis < 3; axis++)
                                             {
                                                 Add(shapes, PLACE * (axis + 1) + corner, NModelText::ToText(std::span(point).subspan(static_cast<size_t>(axis), 1)));
                                             }
                                         }
                                     });
    }
    if(shapes.isEmpty())
    {
        ThrowUnsupported(model.GetMeshes().front().name); // only lines
    }
    QByteArray head;
    Add(head, KIND, "SECTION");
    Add(head, NAME, "HEADER");
    Add(head, 9, "$ACADVER");
    Add(head, 1, "AC1009");
    Add(head, KIND, "ENDSEC");
    Add(head, KIND, "SECTION");
    Add(head, NAME, "TABLES");
    Add(head, KIND, "TABLE");
    Add(head, NAME, "LAYER");
    Add(head, COUNT, QByteArray::number(static_cast<qulonglong>(model.GetMeshes().size())));
    out.Write(head);
    out.Write(layers);
    QByteArray start;
    Add(start, KIND, "ENDTAB");
    Add(start, KIND, "ENDSEC");
    Add(start, KIND, "SECTION");
    Add(start, NAME, "ENTITIES");
    out.Write(start);
    out.Write(shapes);
    out.Write(QByteArrayLiteral("0\nENDSEC\n0\nEOF\n"));
}

}
