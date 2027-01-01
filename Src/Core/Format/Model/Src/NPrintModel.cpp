#include "NPrintModel.h"

#include <QXmlStreamReader>

#include "NArchiveError.h"

namespace NoAdZip
{

namespace
{

// Twelve numbers: three rows for the axes, and one for the offset
[[nodiscard]] NModelPlace ReadPlace(QStringView text)
{
    constexpr qsizetype ROWS = 4;
    constexpr qsizetype COLUMNS = 3;
    const QList<QStringView> words = text.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    NModelPlace place;
    if(words.size() == ROWS * COLUMNS)
    {
        for(qsizetype index = 0; index < words.size(); index++)
        {
            place.cells[static_cast<size_t>(index / COLUMNS * ROWS + index % COLUMNS)] = words[index].toDouble();
        }
    }
    return place;
}

// "#RRGGBB" or "#RRGGBBAA"
void ReadColor(QStringView text, NModelMaterial& material)
{
    constexpr double WHITE = 255;
    constexpr qsizetype SIZE = 7;
    constexpr qsizetype FULL_SIZE = 9;
    const QByteArray bytes = QByteArray::fromHex(text.mid(1).toLatin1());
    if((text.size() == SIZE || text.size() == FULL_SIZE) && bytes.size() == text.size() / 2)
    {
        for(size_t channel = 0; channel < material.color.size(); channel++)
        {
            material.color[channel] = static_cast<quint8>(bytes[static_cast<qsizetype>(channel)]) / WHITE;
        }
        material.alpha = text.size() == FULL_SIZE ? static_cast<quint8>(bytes.back()) / WHITE : 1;
    }
}

}

NPrintModel::NPrintModel(NModelFiles& files, NReadPart readPart)
    : files(files)
    , readPart(std::move(readPart))
{
}

const NPrintModel::NPart& NPrintModel::GetPart(const QString& path)
{
    const auto known = this->parts.find(path);
    if(known != this->parts.end())
    {
        return known->second;
    }
    NPart& part = this->parts[path];
    QHash<int, std::vector<int>> materials; // lists of colors, and the numbers of their materials
    std::shared_ptr<NModelMesh> mesh;
    NObject object;
    int objectNumber = 0;
    int objectColors = -1; // for triangles without a color
    int objectColor = 0;
    int colors = -1; // the list that is read now
    QHash<int, QString> pictures;
    QHash<int, std::vector<std::array<float, 2>>> coords; // lists of places in a picture
    QXmlStreamReader xml(this->readPart(path));
    while(!xml.atEnd())
    {
        const QXmlStreamReader::TokenType token = xml.readNext();
        const QStringView name = xml.name();
        if(token == QXmlStreamReader::EndElement && name == QLatin1StringView("object"))
        {
            object.mesh = std::exchange(mesh, nullptr);
            part.objects.insert(objectNumber, std::exchange(object, {}));
        }
        if(token != QXmlStreamReader::StartElement)
        {
            continue;
        }
        const QXmlStreamAttributes attributes = xml.attributes();
        if(name == QLatin1StringView("vertex") && mesh != nullptr)
        {
            mesh->points.push_back({ attributes.value(QLatin1StringView("x")).toFloat(), attributes.value(QLatin1StringView("y")).toFloat(), attributes.value(QLatin1StringView("z")).toFloat() });
        }
        else if(name == QLatin1StringView("triangle") && mesh != nullptr)
        {
            const bool hasColor = attributes.hasAttribute(QLatin1StringView("pid"));
            const std::vector<int> list = materials.value(hasColor ? attributes.value(QLatin1StringView("pid")).toInt() : objectColors);
            const QStringView first = attributes.value(QLatin1StringView("p1"));
            const int color = first.isEmpty() ? objectColor : first.toInt();
            const bool hasPicture = coords.contains(attributes.value(QLatin1StringView("pid")).toInt());
            const int material = hasPicture && !list.empty() ? list.front() : color >= 0 && static_cast<size_t>(color) < list.size() ? list[static_cast<size_t>(color)]
                                                                                                                                     : -1;
            mesh->AddTriangle(attributes.value(QLatin1StringView("v1")).toUInt(), attributes.value(QLatin1StringView("v2")).toUInt(), attributes.value(QLatin1StringView("v3")).toUInt(), material);
            const auto places = coords.constFind(attributes.value(QLatin1StringView("pid")).toInt());
            if(hasColor && places != coords.cend())
            {
                const std::array<QStringView, 3> values{ first, attributes.value(QLatin1StringView("p2")), attributes.value(QLatin1StringView("p3")) };
                for(size_t corner = 0; corner < values.size(); corner++)
                {
                    const size_t place = (values[corner].isEmpty() ? first : values[corner]).toUInt();
                    if(place < places->size())
                    {
                        (mesh->corners.end() - static_cast<ptrdiff_t>(values.size() - corner))->coord = static_cast<quint32>(mesh->coords.size());
                        mesh->coords.push_back((*places)[place]);
                    }
                }
            }
        }
        else if(name == QLatin1StringView("object"))
        {
            objectNumber = attributes.value(QLatin1StringView("id")).toInt();
            object.name = attributes.value(QLatin1StringView("name")).toString();
            objectColors = attributes.hasAttribute(QLatin1StringView("pid")) ? attributes.value(QLatin1StringView("pid")).toInt() : -1;
            objectColor = attributes.value(QLatin1StringView("pindex")).toInt();
        }
        else if(name == QLatin1StringView("mesh"))
        {
            mesh = std::make_shared<NModelMesh>();
        }
        else if(name == QLatin1StringView("component") || name == QLatin1StringView("item"))
        {
            NComponent component;
            component.number = attributes.value(QLatin1StringView("objectid")).toInt();
            component.place = ReadPlace(attributes.value(QLatin1StringView("transform")));
            for(const QXmlStreamAttribute& attribute : attributes)
            {
                if(attribute.name() == QLatin1StringView("path"))
                {
                    component.path = attribute.value().toString();
                }
            }
            (name == QLatin1StringView("item") ? part.items : object.components).push_back(std::move(component));
        }
        else if(name == QLatin1StringView("basematerials") || name == QLatin1StringView("colorgroup"))
        {
            colors = attributes.value(QLatin1StringView("id")).toInt();
        }
        else if(name == QLatin1StringView("texture2d"))
        {
            pictures.insert(attributes.value(QLatin1StringView("id")).toInt(), attributes.value(QLatin1StringView("path")).toString().section(QLatin1Char('/'), -1));
        }
        else if(name == QLatin1StringView("texture2dgroup"))
        {
            colors = attributes.value(QLatin1StringView("id")).toInt();
            NModelMaterial material;
            material.color = { 1, 1, 1 };
            material.texture = pictures.value(attributes.value(QLatin1StringView("texid")).toInt());
            material.name = material.texture.section(QLatin1Char('.'), 0, 0);
            materials[colors] = { this->files.AddMaterial(std::move(material)) };
            coords[colors] = {};
        }
        else if(name == QLatin1StringView("tex2coord"))
        {
            coords[colors].push_back({ attributes.value(QLatin1StringView("u")).toFloat(), attributes.value(QLatin1StringView("v")).toFloat() });
        }
        else if(name == QLatin1StringView("base") || name == QLatin1StringView("color"))
        {
            NModelMaterial material;
            material.name = attributes.value(QLatin1StringView("name")).toString();
            const bool isBase = name == QLatin1StringView("base");
            ReadColor(attributes.value(isBase ? QLatin1StringView("displaycolor") : QLatin1StringView("color")), material);
            materials[colors].push_back(this->files.AddMaterial(std::move(material)));
        }
    }
    if(xml.hasError() && part.objects.isEmpty())
    {
        ThrowDamaged();
    }
    return part;
}

void NPrintModel::AddMeshes(const QString& path)
{
    for(const NComponent& item : GetPart(path).items)
    {
        AddObject(path, item, {}, {}, 0);
    }
}

void NPrintModel::AddObject(const QString& path, const NComponent& component, const NModelPlace& place, const QString& name, int depth)
{
    constexpr int MAX_DEPTH = 50;
    constexpr int MAX_OBJECTS = 1'000'000;
    this->objectCount++;
    // A damaged file can put an object into itself.
    if(depth > MAX_DEPTH || this->objectCount > MAX_OBJECTS)
    {
        ThrowDamaged();
    }
    const QString partPath = component.path.isEmpty() ? path : component.path;
    const NPart& part = GetPart(partPath);
    const auto object = part.objects.constFind(component.number);
    if(object == part.objects.cend())
    {
        return;
    }
    const NModelPlace inner = place * component.place;
    const QString innerName = object->name.isEmpty() ? name : object->name;
    if(object->mesh != nullptr && !object->mesh->points.empty())
    {
        this->files.AddMesh(innerName, [mesh = object->mesh]
                            {
                                return mesh;
                            },
                            inner);
    }
    for(const NComponent& child : object->components)
    {
        AddObject(partPath, child, inner, innerName, depth + 1);
    }
}

}
