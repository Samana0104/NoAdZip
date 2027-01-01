#include "NMikuWriter.h"

#include "NByteBuilder.h"
#include "NModelInput.h"
#include "NModelNames.h"
#include "NModelText.h"
#include "NPackField.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 NONE = 0xFFFFFFFF;
constexpr float DARK = 0.4F; // how much of the color is still there without light

using NParts = std::vector<std::pair<QString, NModelInput::NPart>>;

// Place, direction, and place in the texture
void AddPoint(NByteBuilder& out, const NModelInput::NPart& part, size_t point)
{
    out.AddFloats(part.points[point]);
    out.AddFloats(part.normals[point]);
    out.AddFloats(part.coords.empty() ? std::array<float, 2>{} : std::array{ part.coords[point][0], 1 - part.coords[point][1] });
}

[[nodiscard]] std::array<float, 3> Darken(const std::array<float, 3>& color)
{
    return { color[0] * DARK, color[1] * DARK, color[2] * DARK };
}

void AddText(NByteBuilder& out, const QString& text)
{
    NByteBuilder letters;
    for(const QChar letter : text)
    {
        letters.AddLe(static_cast<quint16>(letter.unicode()));
    }
    out.AddLe(NPackField::Fit<quint32>(letters.GetBytes().size()));
    out.AddBytes(letters.GetBytes());
}

[[nodiscard]] NByteBuilder MakeNew(const NModelInput& model, const NParts& parts, const QStringList& images)
{
    constexpr float VERSION = 2;
    constexpr quint8 INDEX_SIZE = sizeof(quint32);
    constexpr quint8 UTF16 = 0;
    constexpr quint8 TWO_SIDES = 1;
    constexpr quint16 BONE_FLAGS = 0x1E; // can turn and move, visible, and can be used
    NByteBuilder out;
    out.AddBytes(QByteArrayLiteral("PMX "));
    out.AddFloats(std::array{ VERSION });
    // How texts are stored, more places in textures, and the sizes of all kinds of numbers
    const QByteArray settings = QByteArray(1, static_cast<char>(UTF16)) + '\0' + QByteArray(6, static_cast<char>(INDEX_SIZE));
    out.AddU8(static_cast<quint8>(settings.size()));
    out.AddBytes(settings);
    const QString name = model.GetMeshes().front().name;
    for(const QString& text : { name, name, QString(), QString() })
    {
        AddText(out, text);
    }

    quint64 pointCount = 0;
    quint64 cornerCount = 0;
    for(const auto& [partName, part] : parts)
    {
        pointCount += part.points.size();
        cornerCount += part.triangles.size();
    }
    out.AddLe(NPackField::Fit<quint32>(pointCount));
    for(const auto& [partName, part] : parts)
    {
        for(size_t point = 0; point < part.points.size(); point++)
        {
            AddPoint(out, part, point);
            out.AddU8(0); // hangs on one bone
            out.AddLe(quint32{ 0 });
            out.AddFloats(std::array{ 1.0F }); // the outline
        }
    }
    out.AddLe(NPackField::Fit<quint32>(cornerCount));
    quint32 start = 0;
    for(const auto& [partName, part] : parts)
    {
        for(const quint32 corner : part.triangles)
        {
            out.AddLe(start + corner);
        }
        start += static_cast<quint32>(part.points.size());
    }
    out.AddLe(static_cast<quint32>(images.size()));
    for(const QString& image : images)
    {
        AddText(out, image);
    }
    const std::vector<NModelInput::NMaterial> materials = model.GetAllMaterials();
    out.AddLe(static_cast<quint32>(parts.size()));
    for(const auto& [partName, part] : parts)
    {
        const NModelInput::NMaterial& material = materials[model.GetMaterialNumber(part.material)];
        const std::array<float, 3> color = NModelText::ToFloats(material.color);
        AddText(out, material.name);
        AddText(out, material.name);
        out.AddFloats(color);
        out.AddFloats(std::array{ static_cast<float>(material.alpha), 0.0F, 0.0F, 0.0F, 1.0F }); // and highlights
        out.AddFloats(Darken(color));
        out.AddU8(TWO_SIDES);
        out.AddFloats(std::array{ 0.0F, 0.0F, 0.0F, 1.0F, 1.0F }); // the outline
        out.AddLe(material.image == NModelInput::NONE ? NONE : static_cast<quint32>(material.image));
        out.AddLe(NONE); // reflections
        out.AddU8(0);
        out.AddU8(1); // the shades come with the program
        out.AddU8(0);
        AddText(out, {});
        out.AddLe(static_cast<quint32>(part.triangles.size()));
    }

    const QString center = QStringLiteral("\u30BB\u30F3\u30BF\u30FC"); // the name that the program expects
    out.AddLe(quint32{ 1 });
    AddText(out, center);
    AddText(out, QStringLiteral("center"));
    out.AddFloats(std::array{ 0.0F, 0.0F, 0.0F });
    out.AddLe(NONE); // no parent
    out.AddLe(quint32{ 0 });
    out.AddLe(BONE_FLAGS);
    out.AddFloats(std::array{ 0.0F, 1.0F, 0.0F }); // where it ends
    out.AddLe(quint32{ 0 });                       // faces to choose from
    // Two groups always have to be there.
    out.AddLe(quint32{ 2 });
    AddText(out, QStringLiteral("Root"));
    AddText(out, QStringLiteral("Root"));
    out.AddU8(1);
    out.AddLe(quint32{ 1 });
    out.AddU8(0);
    out.AddLe(quint32{ 0 });
    AddText(out, QStringLiteral("\u8868\u60C5"));
    AddText(out, QStringLiteral("Exp"));
    out.AddU8(1);
    out.AddLe(quint32{ 0 });
    out.AddLe(quint32{ 0 }); // bodies
    out.AddLe(quint32{ 0 }); // joints
    return out;
}

// Texts are in Japanese, but only the letters of English are the same everywhere.
[[nodiscard]] QByteArray MakeOldText(const QString& text, qsizetype size)
{
    const QByteArray name = NModelNames().Add(text);
    const QByteArray field = NPackField::Pad(name.left(size - 1), size);
    return field;
}

[[nodiscard]] NByteBuilder MakeOld(const NModelInput& model, const NParts& parts, const QStringList& images)
{
    constexpr qsizetype NAME_SIZE = 20;
    constexpr qsizetype COMMENT_SIZE = 256;
    constexpr float VERSION = 1;
    constexpr quint8 FULL_WEIGHT = 100;
    constexpr quint16 NO_BONE = 0xFFFF;
    constexpr quint8 TURN_AND_MOVE = 1;
    NByteBuilder out;
    out.AddBytes(QByteArrayLiteral("Pmd"));
    out.AddFloats(std::array{ VERSION });
    out.AddBytes(MakeOldText(model.GetMeshes().front().name, NAME_SIZE));
    out.AddBytes(NPackField::Pad({}, COMMENT_SIZE));
    quint64 pointCount = 0;
    quint64 cornerCount = 0;
    for(const auto& [name, part] : parts)
    {
        pointCount += part.points.size();
        cornerCount += part.triangles.size();
    }
    out.AddLe(quint32{ NPackField::Fit<quint16>(pointCount) });
    for(const auto& [name, part] : parts)
    {
        for(size_t point = 0; point < part.points.size(); point++)
        {
            AddPoint(out, part, point);
            out.AddLe(quint32{ 0 }); // two bones
            out.AddU8(FULL_WEIGHT);
            out.AddU8(0); // the outline
        }
    }
    out.AddLe(NPackField::Fit<quint32>(cornerCount));
    size_t start = 0;
    for(const auto& [name, part] : parts)
    {
        for(const quint32 corner : part.triangles)
        {
            out.AddLe(static_cast<quint16>(start + corner));
        }
        start += part.points.size();
    }
    const std::vector<NModelInput::NMaterial> materials = model.GetAllMaterials();
    out.AddLe(static_cast<quint32>(parts.size()));
    for(const auto& [name, part] : parts)
    {
        const NModelInput::NMaterial& material = materials[model.GetMaterialNumber(part.material)];
        const std::array<float, 3> color = NModelText::ToFloats(material.color);
        const QString image = NModelInput::GetImageName(material, images);
        const bool isPlain = std::ranges::all_of(image, [](QChar letter)
                                                 {
                                                     constexpr char16_t LAST_PLAIN = 0x7F;
                                                     return letter.unicode() <= LAST_PLAIN;
                                                 });
        if(!isPlain || image.size() > NAME_SIZE)
        {
            ThrowUnsupported(image); // no space for the name
        }
        out.AddFloats(color);
        out.AddFloats(std::array{ static_cast<float>(material.alpha), 1.0F, 0.0F, 0.0F, 0.0F }); // and highlights
        out.AddFloats(Darken(color));
        out.AddU8(0); // the shades come with the program
        out.AddU8(0); // the outline
        out.AddLe(static_cast<quint32>(part.triangles.size()));
        out.AddBytes(NPackField::Pad(image.toLatin1(), NAME_SIZE));
    }
    out.AddLe(quint16{ 1 });                                                                         // bones
    out.AddBytes(NPackField::Pad(QByteArrayLiteral("\x83\x5A\x83\x93\x83\x5E\x81\x5B"), NAME_SIZE)); // "center" in Shift JIS
    out.AddLe(NO_BONE);
    out.AddLe(quint16{ 0 });
    out.AddU8(TURN_AND_MOVE);
    out.AddLe(quint16{ 0 });
    out.AddFloats(std::array{ 0.0F, 0.0F, 0.0F });
    out.AddLe(quint16{ 0 }); // chains of bones
    out.AddLe(quint16{ 0 }); // faces to choose from
    out.AddU8(0);            // and their list
    out.AddU8(0);            // groups of bones
    out.AddLe(quint32{ 0 }); // bones in groups
    return out;
}

}

QStringList NMikuWriter::GetSuffixes() const
{
    return { QStringLiteral("pmx"), QStringLiteral("pmd") };
}

void NMikuWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    const NModelInput model(job, input, true);
    const QStringList images = model.WriteImages(out);
    NParts parts = model.MakeAllParts();
    for(auto& [name, part] : parts)
    {
        part.MakeNormals();
    }
    const NByteBuilder data = job.suffix == QLatin1StringView("pmx") ? MakeNew(model, parts, images) : MakeOld(model, parts, images);
    out.Write(data.GetBytes());
}

}
