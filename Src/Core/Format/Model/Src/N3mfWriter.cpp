#include "N3mfWriter.h"

#include <QFileInfo>
#include <QXmlStreamWriter>

#include "NArchiveError.h"
#include "NModelInput.h"
#include "NModelText.h"
#include "NZipWriter.h"

namespace NoAdZip
{

namespace
{

constexpr int BASE_ID = 1; // of the list of materials
constexpr size_t CORNERS = 3;

[[nodiscard]] QString MakeColor(const std::array<double, CORNERS>& color, double alpha)
{
    constexpr double MAX_PART = 255;
    QString text = QStringLiteral("#");
    for(const double part : { color[0], color[1], color[2], alpha })
    {
        text += QStringLiteral("%1").arg(std::lround(std::clamp(part, 0.0, 1.0) * MAX_PART), 2, 16, QLatin1Char('0')).toUpper();
    }
    return text;
}

class NPrintBuilder final
{
public:
    explicit NPrintBuilder(const NModelInput& model)
        : model(model)
        , materials(model.GetAllMaterials())
    {
    }

    [[nodiscard]] QByteArray Make()
    {
        this->xml.setAutoFormatting(true);
        this->xml.setAutoFormattingIndent(1);
        this->xml.writeStartDocument();
        this->xml.writeStartElement("model");
        this->xml.writeAttribute("unit", "millimeter");
        this->xml.writeDefaultNamespace("http://schemas.microsoft.com/3dmanufacturing/core/2015/02");
        this->xml.writeNamespace(SURFACES, "m");
        this->xml.writeStartElement("resources");
        AddMaterials();
        std::vector<int> objects;
        for(const NModelInput::NMesh& mesh : this->model.GetMeshes())
        {
            const std::optional<int> object = AddObject(mesh);
            if(object.has_value())
            {
                objects.push_back(*object);
            }
        }
        if(objects.empty())
        {
            ThrowUnsupported(this->model.GetMeshes().front().name); // only lines
        }
        this->xml.writeEndElement();
        this->xml.writeStartElement("build");
        for(const int object : objects)
        {
            this->xml.writeEmptyElement("item");
            this->xml.writeAttribute("objectid", QString::number(object));
        }
        this->xml.writeEndDocument();
        return this->text;
    }

private:
    static constexpr auto SURFACES = "http://schemas.microsoft.com/3dmanufacturing/material/2015/02";

    [[nodiscard]] QString TakeId()
    {
        this->lastId++;
        return QString::number(this->lastId);
    }

    void AddMaterials()
    {
        this->xml.writeStartElement("basematerials");
        this->xml.writeAttribute("id", TakeId());
        for(const NModelInput::NMaterial& material : this->materials)
        {
            this->xml.writeEmptyElement("base");
            this->xml.writeAttribute("name", material.name);
            this->xml.writeAttribute("displaycolor", MakeColor(material.color, material.alpha));
        }
        this->xml.writeEndElement();
        for(const NModelInput::NImage& image : this->model.GetImages())
        {
            this->pictures.push_back(TakeId());
            this->xml.writeEmptyElement(SURFACES, "texture2d");
            this->xml.writeAttribute("id", this->pictures.back());
            this->xml.writeAttribute("path", QStringLiteral("/3D/Textures/") + image.name);
            this->xml.writeAttribute("contenttype", image.mimeType);
        }
    }

    // What the corners of a face point to
    struct NGroup
    {
        QString id;
        std::map<std::array<float, CORNERS>, qsizetype> known;
        QStringList items; // colors, or places in a picture
    };

    [[nodiscard]] static qsizetype Find(NGroup& group, const std::array<float, CORNERS>& value, const QString& item)
    {
        const auto [place, isNew] = group.known.try_emplace(value, group.items.size());
        if(isNew)
        {
            group.items.push_back(item);
        }
        return place->second;
    }

    [[nodiscard]] std::optional<int> AddObject(const NModelInput::NMesh& mesh)
    {
        const NModelMesh& shape = mesh.shape;
        std::map<int, NGroup> coords; // by the material
        NGroup colors;
        struct NTriangle
        {
            std::array<quint32, CORNERS> points{};
            QString group;
            std::array<qsizetype, CORNERS> values{};
            bool isSame = false; // the three values are always the same
        };
        std::vector<NTriangle> triangles;
        NModelInput::ForEachTriangle(shape, [&](const std::array<NModelMesh::NCorner, CORNERS>& corners, int material)
                                     {
                                         NTriangle triangle;
                                         triangle.points = { corners[0].point, corners[1].point, corners[2].point };
                                         if(triangle.points[0] == triangle.points[1] || triangle.points[1] == triangle.points[2] || triangle.points[0] == triangle.points[2])
                                         {
                                             return; // not allowed
                                         }
                                         const size_t number = this->model.GetMaterialNumber(material);
                                         const bool hasCoords = std::ranges::all_of(corners, [&shape](const NModelMesh::NCorner& corner)
                                                                                    {
                                                                                        return corner.coord < shape.coords.size();
                                                                                    });
                                         const bool hasPicture = hasCoords && this->materials[number].image != NModelInput::NONE;
                                         NGroup& group = hasPicture ? coords[material] : colors;
                                         if(hasPicture || !shape.colors.empty())
                                         {
                                             group.id = group.id.isEmpty() ? TakeId() : group.id;
                                             triangle.group = group.id;
                                             for(size_t corner = 0; corner < CORNERS; corner++)
                                             {
                                                 const std::array<float, 2> coord = hasPicture ? shape.coords[corners[corner].coord] : std::array<float, 2>{};
                                                 const std::array<float, CORNERS> value = hasPicture ? std::array{ coord[0], coord[1], 0.0F } : shape.colors[corners[corner].point];
                                                 triangle.values[corner] = Find(group, value, hasPicture ? QString::fromLatin1(NModelText::ToText(coord)) : MakeColor({ value[0], value[1], value[2] }, 1));
                                             }
                                         }
                                         else
                                         {
                                             triangle.group = QString::number(BASE_ID);
                                             triangle.values[0] = static_cast<qsizetype>(number);
                                             triangle.isSame = true;
                                         }
                                         triangles.push_back(triangle);
                                     });
        if(triangles.empty())
        {
            return std::nullopt;
        }
        for(const auto& [material, group] : coords)
        {
            this->xml.writeStartElement(SURFACES, "texture2dgroup");
            this->xml.writeAttribute("id", group.id);
            this->xml.writeAttribute("texid", this->pictures[this->materials[static_cast<size_t>(material)].image]);
            for(const QString& item : group.items)
            {
                this->xml.writeEmptyElement(SURFACES, "tex2coord");
                this->xml.writeAttribute("u", item.section(QLatin1Char(' '), 0, 0));
                this->xml.writeAttribute("v", item.section(QLatin1Char(' '), 1, 1));
            }
            this->xml.writeEndElement();
        }
        if(!colors.items.isEmpty())
        {
            this->xml.writeStartElement(SURFACES, "colorgroup");
            this->xml.writeAttribute("id", colors.id);
            for(const QString& item : std::as_const(colors.items))
            {
                this->xml.writeEmptyElement(SURFACES, "color");
                this->xml.writeAttribute("color", item);
            }
            this->xml.writeEndElement();
        }

        this->xml.writeStartElement("object");
        this->xml.writeAttribute("id", TakeId());
        this->xml.writeAttribute("type", "model");
        this->xml.writeAttribute("name", mesh.name);
        this->xml.writeAttribute("pid", QString::number(BASE_ID));
        this->xml.writeAttribute("pindex", "0");
        this->xml.writeStartElement("mesh");
        this->xml.writeStartElement("vertices");
        for(const std::array<float, CORNERS>& point : shape.points)
        {
            this->xml.writeEmptyElement("vertex");
            this->xml.writeAttribute("x", NModelText::ToText(std::span(point).first(1)));
            this->xml.writeAttribute("y", NModelText::ToText(std::span(point).subspan(1, 1)));
            this->xml.writeAttribute("z", NModelText::ToText(std::span(point).subspan(2, 1)));
        }
        this->xml.writeEndElement();
        this->xml.writeStartElement("triangles");
        for(const NTriangle& triangle : triangles)
        {
            this->xml.writeEmptyElement("triangle");
            this->xml.writeAttribute("v1", QString::number(triangle.points[0]));
            this->xml.writeAttribute("v2", QString::number(triangle.points[1]));
            this->xml.writeAttribute("v3", QString::number(triangle.points[2]));
            this->xml.writeAttribute("pid", triangle.group);
            this->xml.writeAttribute("p1", QString::number(triangle.values[0]));
            if(!triangle.isSame)
            {
                this->xml.writeAttribute("p2", QString::number(triangle.values[1]));
                this->xml.writeAttribute("p3", QString::number(triangle.values[2]));
            }
        }
        this->xml.writeEndElement();
        this->xml.writeEndElement();
        this->xml.writeEndElement();
        return this->lastId;
    }

    const NModelInput& model;
    std::vector<NModelInput::NMaterial> materials;
    QStringList pictures; // the numbers of the pictures
    int lastId = 0;
    QByteArray text;
    QXmlStreamWriter xml{ &this->text };
};

// Tells which part of the zip file is what.
[[nodiscard]] QByteArray MakeLinks(const QList<std::pair<QString, QString>>& links)
{
    QByteArray text;
    QXmlStreamWriter xml(&text);
    xml.writeStartDocument();
    xml.writeStartElement("Relationships");
    xml.writeDefaultNamespace("http://schemas.openxmlformats.org/package/2006/relationships");
    for(qsizetype number = 0; number < links.size(); number++)
    {
        xml.writeEmptyElement("Relationship");
        xml.writeAttribute("Target", links[number].first);
        xml.writeAttribute("Id", QStringLiteral("rel%1").arg(number));
        xml.writeAttribute("Type", links[number].second);
    }
    xml.writeEndDocument();
    return text;
}

[[nodiscard]] QByteArray MakeKinds(const NModelInput& model)
{
    QMap<QString, QByteArray> kinds{
        { QStringLiteral("rels"), QByteArrayLiteral("application/vnd.openxmlformats-package.relationships+xml") },
        { QStringLiteral("model"), QByteArrayLiteral("application/vnd.ms-package.3dmanufacturing-3dmodel+xml") }
    };
    for(const NModelInput::NImage& image : model.GetImages())
    {
        kinds.insert(QFileInfo(image.name).suffix().toLower(), image.mimeType);
    }
    QByteArray text;
    QXmlStreamWriter xml(&text);
    xml.writeStartDocument();
    xml.writeStartElement("Types");
    xml.writeDefaultNamespace("http://schemas.openxmlformats.org/package/2006/content-types");
    for(const auto& [suffix, kind] : kinds.asKeyValueRange())
    {
        xml.writeEmptyElement("Default");
        xml.writeAttribute("Extension", suffix);
        xml.writeAttribute("ContentType", kind);
    }
    xml.writeEndDocument();
    return text;
}

}

QStringList N3mfWriter::GetSuffixes() const
{
    return { QStringLiteral("3mf") };
}

void N3mfWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    const NModelInput model(job, input);
    model.CheckImages();
    NPackJob inner;
    inner.suffix = QStringLiteral("zip");
    inner.level = job.level;
    inner.items.push_back(NPackItem::Make(QStringLiteral("[Content_Types].xml"), MakeKinds(model)));
    inner.items.push_back(NPackItem::Make(QStringLiteral("_rels/.rels"), MakeLinks({ { QStringLiteral("/3D/3dmodel.model"), QStringLiteral("http://schemas.microsoft.com/3dmanufacturing/2013/01/3dmodel") } })));
    inner.items.push_back(NPackItem::Make(QStringLiteral("3D/3dmodel.model"), NPrintBuilder(model).Make()));
    QList<std::pair<QString, QString>> links;
    for(const NModelInput::NImage& image : model.GetImages())
    {
        links.push_back({ QStringLiteral("/3D/Textures/") + image.name, QStringLiteral("http://schemas.microsoft.com/3dmanufacturing/2013/01/3dtexture") });
        inner.items.push_back(NPackItem::Make(QStringLiteral("3D/Textures/") + image.name, image.data));
    }
    if(!links.isEmpty())
    {
        inner.items.push_back(NPackItem::Make(QStringLiteral("3D/_rels/3dmodel.model.rels"), MakeLinks(links)));
    }
    NZipWriter::Write(inner, input, out, { .storedPaths = {}, .hasTimes = false });
}

}
