#include "NColladaWriter.h"

#include <QUrl>
#include <QXmlStreamWriter>

#include "NArchiveError.h"
#include "NModelInput.h"
#include "NModelText.h"

namespace NoAdZip
{

namespace
{

class NColladaBuilder final
{
public:
    NColladaBuilder(const NModelInput& model, QStringList images)
        : model(model)
        , materials(model.GetAllMaterials())
        , images(std::move(images))
    {
    }

    [[nodiscard]] QByteArray Make()
    {
        this->xml.setAutoFormatting(true);
        this->xml.setAutoFormattingIndent(1);
        this->xml.writeStartDocument();
        this->xml.writeStartElement("COLLADA");
        this->xml.writeDefaultNamespace("http://www.collada.org/2005/11/COLLADASchema");
        this->xml.writeAttribute("version", "1.4.1");
        this->xml.writeStartElement("asset");
        this->xml.writeStartElement("contributor");
        this->xml.writeTextElement("authoring_tool", "NoAdZip");
        this->xml.writeEndElement();
        const QString now = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
        this->xml.writeTextElement("created", now);
        this->xml.writeTextElement("modified", now);
        this->xml.writeTextElement("up_axis", "Y_UP");
        this->xml.writeEndElement();
        AddMaterials();
        AddShapes();
        AddScene();
        this->xml.writeEndDocument();
        return this->text;
    }

private:
    static constexpr size_t CORNERS = 3;

    using NTriangles = std::vector<std::array<NModelMesh::NCorner, CORNERS>>;
    // The material, and whether there are places in the picture and directions
    using NKey = std::tuple<int, bool, bool>;

    [[nodiscard]] static QString MakeId(QLatin1StringView kind, size_t number)
    {
        const QString id = kind + QLatin1Char('-') + QString::number(number);
        return id;
    }

    void StartElement(const char* element, QLatin1StringView kind, size_t number, const QString& name = {})
    {
        this->xml.writeStartElement(element);
        this->xml.writeAttribute("id", MakeId(kind, number));
        if(!name.isEmpty())
        {
            this->xml.writeAttribute("name", name);
        }
    }

    void AddMaterials()
    {
        if(!this->images.isEmpty())
        {
            this->xml.writeStartElement("library_images");
            for(qsizetype number = 0; number < this->images.size(); number++)
            {
                StartElement("image", IMAGE, static_cast<size_t>(number));
                this->xml.writeTextElement("init_from", QUrl::toPercentEncoding(this->images[number]));
                this->xml.writeEndElement();
            }
            this->xml.writeEndElement();
        }
        this->xml.writeStartElement("library_effects");
        for(size_t number = 0; number < this->materials.size(); number++)
        {
            StartElement("effect", EFFECT, number);
            AddEffect(this->materials[number]);
            this->xml.writeEndElement();
        }
        this->xml.writeEndElement();
        this->xml.writeStartElement("library_materials");
        for(size_t number = 0; number < this->materials.size(); number++)
        {
            StartElement("material", MATERIAL, number, this->materials[number].name);
            this->xml.writeEmptyElement("instance_effect");
            this->xml.writeAttribute("url", QLatin1Char('#') + MakeId(EFFECT, number));
            this->xml.writeEndElement();
        }
        this->xml.writeEndElement();
    }

    void AddEffect(const NModelInput::NMaterial& material)
    {
        this->xml.writeStartElement("profile_COMMON");
        const bool hasImage = material.image != NModelInput::NONE;
        if(hasImage)
        {
            this->xml.writeStartElement("newparam");
            this->xml.writeAttribute("sid", "surface");
            this->xml.writeStartElement("surface");
            this->xml.writeAttribute("type", "2D");
            this->xml.writeTextElement("init_from", MakeId(IMAGE, static_cast<size_t>(material.image)));
            this->xml.writeEndElement();
            this->xml.writeEndElement();
            this->xml.writeStartElement("newparam");
            this->xml.writeAttribute("sid", "sampler");
            this->xml.writeStartElement("sampler2D");
            this->xml.writeTextElement("source", "surface");
            this->xml.writeEndElement();
            this->xml.writeEndElement();
        }
        this->xml.writeStartElement("technique");
        this->xml.writeAttribute("sid", "common");
        this->xml.writeStartElement("lambert");
        this->xml.writeStartElement("diffuse");
        if(hasImage)
        {
            this->xml.writeEmptyElement("texture");
            this->xml.writeAttribute("texture", "sampler");
            this->xml.writeAttribute("texcoord", "UVMap");
        }
        else
        {
            const std::array<float, CORNERS> color = NModelText::ToFloats(material.color);
            this->xml.writeTextElement("color", NModelText::ToText(std::array{ color[0], color[1], color[2], 1.0F }));
        }
        this->xml.writeEndElement();
        if(material.alpha < 1)
        {
            this->xml.writeStartElement("transparent");
            this->xml.writeAttribute("opaque", "A_ONE");
            this->xml.writeTextElement("color", "1 1 1 1");
            this->xml.writeEndElement();
            this->xml.writeStartElement("transparency");
            this->xml.writeTextElement("float", NModelText::ToText(std::array{ static_cast<float>(material.alpha) }));
            this->xml.writeEndElement();
        }
        this->xml.writeEndElement();
        this->xml.writeEndElement();
        this->xml.writeEndElement();
    }

    template <size_t SIZE>
    void AddSource(const QString& id, const std::vector<std::array<float, SIZE>>& vectors, const std::array<const char*, SIZE>& names)
    {
        this->xml.writeStartElement("source");
        this->xml.writeAttribute("id", id);
        this->xml.writeStartElement("float_array");
        this->xml.writeAttribute("id", id + QStringLiteral("-array"));
        this->xml.writeAttribute("count", QString::number(vectors.size() * SIZE));
        this->xml.writeCharacters(NModelText::ToList(vectors, " "));
        this->xml.writeEndElement();
        this->xml.writeStartElement("technique_common");
        this->xml.writeStartElement("accessor");
        this->xml.writeAttribute("source", QLatin1Char('#') + id + QStringLiteral("-array"));
        this->xml.writeAttribute("count", QString::number(vectors.size()));
        this->xml.writeAttribute("stride", QString::number(SIZE));
        for(const char* const name : names)
        {
            this->xml.writeEmptyElement("param");
            this->xml.writeAttribute("name", name);
            this->xml.writeAttribute("type", "float");
        }
        this->xml.writeEndElement();
        this->xml.writeEndElement();
        this->xml.writeEndElement();
    }

    void AddInput(const char* meaning, const QString& source, int offset)
    {
        this->xml.writeEmptyElement("input");
        this->xml.writeAttribute("semantic", meaning);
        this->xml.writeAttribute("source", QLatin1Char('#') + source);
        if(offset >= 0)
        {
            this->xml.writeAttribute("offset", QString::number(offset));
        }
    }

    void AddShapes()
    {
        this->xml.writeStartElement("library_geometries");
        const std::vector<NModelInput::NMesh>& meshes = this->model.GetMeshes();
        for(size_t number = 0; number < meshes.size(); number++)
        {
            const NModelMesh& shape = meshes[number].shape;
            std::map<NKey, NTriangles> parts;
            NModelInput::ForEachTriangle(shape, [&parts, &shape](const std::array<NModelMesh::NCorner, CORNERS>& corners, int material)
                                         {
                                             const bool hasCoords = std::ranges::all_of(corners, [&shape](const NModelMesh::NCorner& corner)
                                                                                        {
                                                                                            return corner.coord < shape.coords.size();
                                                                                        });
                                             const bool hasNormals = std::ranges::all_of(corners, [&shape](const NModelMesh::NCorner& corner)
                                                                                         {
                                                                                             return corner.normal < shape.normals.size();
                                                                                         });
                                             parts[{ material, hasCoords, hasNormals }].push_back(corners);
                                         });
            if(parts.empty())
            {
                continue; // only lines
            }
            const QString id = MakeId(SHAPE, number);
            StartElement("geometry", SHAPE, number, meshes[number].name);
            this->xml.writeStartElement("mesh");
            AddSource<3>(id + POINTS, shape.points, { "X", "Y", "Z" });
            if(!shape.normals.empty())
            {
                AddSource<3>(id + NORMALS, shape.normals, { "X", "Y", "Z" });
            }
            if(!shape.coords.empty())
            {
                AddSource<2>(id + COORDS, shape.coords, { "S", "T" });
            }
            if(!shape.colors.empty())
            {
                AddSource<3>(id + COLORS, shape.colors, { "R", "G", "B" });
            }
            this->xml.writeStartElement("vertices");
            this->xml.writeAttribute("id", id + QStringLiteral("-vertices"));
            AddInput("POSITION", id + POINTS, NModelInput::NONE);
            this->xml.writeEndElement();
            NScenePart& used = this->scene.emplace_back(number, std::set<size_t>());
            for(const auto& [key, triangles] : parts)
            {
                used.second.insert(this->model.GetMaterialNumber(std::get<0>(key)));
                AddTriangles(id, shape, key, triangles);
            }
            this->xml.writeEndElement();
            this->xml.writeEndElement();
        }
        this->xml.writeEndElement();
        if(this->scene.empty())
        {
            ThrowUnsupported(meshes.front().name);
        }
    }

    void AddTriangles(const QString& id, const NModelMesh& shape, const NKey& key, const NTriangles& triangles)
    {
        const auto& [material, hasCoords, hasNormals] = key;
        this->xml.writeStartElement("triangles");
        this->xml.writeAttribute("material", MakeId(MATERIAL, this->model.GetMaterialNumber(material)));
        this->xml.writeAttribute("count", QString::number(triangles.size()));
        AddInput("VERTEX", id + QStringLiteral("-vertices"), 0);
        int offset = 0;
        if(hasNormals)
        {
            offset++;
            AddInput("NORMAL", id + NORMALS, offset);
        }
        if(hasCoords)
        {
            offset++;
            AddInput("TEXCOORD", id + COORDS, offset);
            this->xml.writeAttribute("set", "0");
        }
        if(!shape.colors.empty())
        {
            AddInput("COLOR", id + COLORS, 0);
        }
        QByteArray numbers;
        const auto add = [&numbers](quint32 number)
        {
            numbers += numbers.isEmpty() ? "" : " ";
            numbers += QByteArray::number(number);
        };
        for(const std::array<NModelMesh::NCorner, CORNERS>& corners : triangles)
        {
            for(const NModelMesh::NCorner& corner : corners)
            {
                add(corner.point);
                if(hasNormals)
                {
                    add(corner.normal);
                }
                if(hasCoords)
                {
                    add(corner.coord);
                }
            }
        }
        this->xml.writeTextElement("p", numbers);
        this->xml.writeEndElement();
    }

    void AddScene()
    {
        this->xml.writeStartElement("library_visual_scenes");
        StartElement("visual_scene", SCENE, 0);
        for(const NScenePart& item : this->scene)
        {
            StartElement("node", NODE, item.first, this->model.GetMeshes()[item.first].name);
            this->xml.writeStartElement("instance_geometry");
            this->xml.writeAttribute("url", QLatin1Char('#') + MakeId(SHAPE, item.first));
            this->xml.writeStartElement("bind_material");
            this->xml.writeStartElement("technique_common");
            for(const size_t material : item.second)
            {
                const QString id = MakeId(MATERIAL, material);
                this->xml.writeStartElement("instance_material");
                this->xml.writeAttribute("symbol", id);
                this->xml.writeAttribute("target", QLatin1Char('#') + id);
                if(this->materials[material].image != NModelInput::NONE)
                {
                    this->xml.writeEmptyElement("bind_vertex_input");
                    this->xml.writeAttribute("semantic", "UVMap");
                    this->xml.writeAttribute("input_semantic", "TEXCOORD");
                    this->xml.writeAttribute("input_set", "0");
                }
                this->xml.writeEndElement();
            }
            this->xml.writeEndElement();
            this->xml.writeEndElement();
            this->xml.writeEndElement();
            this->xml.writeEndElement();
        }
        this->xml.writeEndElement();
        this->xml.writeEndElement();
        this->xml.writeStartElement("scene");
        this->xml.writeEmptyElement("instance_visual_scene");
        this->xml.writeAttribute("url", QLatin1Char('#') + MakeId(SCENE, 0));
        this->xml.writeEndElement();
    }

    using NScenePart = std::pair<size_t, std::set<size_t>>; // a mesh, and its materials

    static constexpr QLatin1StringView IMAGE{ "image" };
    static constexpr QLatin1StringView EFFECT{ "effect" };
    static constexpr QLatin1StringView MATERIAL{ "material" };
    static constexpr QLatin1StringView SHAPE{ "shape" };
    static constexpr QLatin1StringView NODE{ "node" };
    static constexpr QLatin1StringView SCENE{ "scene" };
    static constexpr QLatin1StringView POINTS{ "-points" };
    static constexpr QLatin1StringView NORMALS{ "-normals" };
    static constexpr QLatin1StringView COORDS{ "-coords" };
    static constexpr QLatin1StringView COLORS{ "-colors" };

    const NModelInput& model;
    std::vector<NModelInput::NMaterial> materials;
    QStringList images;
    std::vector<NScenePart> scene;
    QByteArray text;
    QXmlStreamWriter xml{ &this->text };
};

}

QStringList NColladaWriter::GetSuffixes() const
{
    return { QStringLiteral("dae") };
}

void NColladaWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    const NModelInput model(job, input);
    const QStringList images = model.WriteImages(out);
    const QByteArray text = NColladaBuilder(model, images).Make();
    out.Write(text);
}

}
