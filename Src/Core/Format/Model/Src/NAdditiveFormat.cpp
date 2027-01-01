#include "NAdditiveFormat.h"

#include "NArchiveError.h"
#include "NDocumentFiles.h"
#include "NModelFiles.h"
#include "NXmlElement.h"

namespace NoAdZip
{

namespace
{

[[nodiscard]] double ReadPart(const NXmlElement& parent, QLatin1StringView name, double missing = 0)
{
    bool isNumber = false;
    const double number = parent.GetChildText(name).toDouble(&isNumber);
    return isNumber ? number : missing;
}

[[nodiscard]] std::array<double, 3> ReadColor(const NXmlElement& color)
{
    return { ReadPart(color, QLatin1StringView("r")), ReadPart(color, QLatin1StringView("g")), ReadPart(color, QLatin1StringView("b")) };
}

[[nodiscard]] QString ReadName(const NXmlElement& element)
{
    QString name;
    for(const NXmlElement& child : element.children)
    {
        if(child.name == QLatin1StringView("metadata") && child.GetAttribute(QLatin1StringView("type")).compare(QLatin1StringView("name"), Qt::CaseInsensitive) == 0)
        {
            name = child.text.trimmed();
        }
    }
    return name;
}

class NAdditiveReader final
{
public:
    NAdditiveReader(NPackedReader& reader, const NFileReaderPtr& file)
        : files(reader)
        , root(NXmlElement::ReadTree(NDocumentFiles::Read(*file)))
    {
    }

    void Read()
    {
        const NXmlElement* const model = this->root.Find(QLatin1StringView("amf"));
        if(model == nullptr)
        {
            ThrowDamaged();
        }
        for(const NXmlElement& child : model->children)
        {
            if(child.name == QLatin1StringView("material"))
            {
                AddMaterial(child);
            }
        }
        QSet<QString> used; // objects that are part of a group
        for(const NXmlElement& child : model->children)
        {
            const QString id = child.GetAttribute(QLatin1StringView("id"));
            if(child.name == QLatin1StringView("object"))
            {
                this->objects.insert(id, { ReadName(child), LoadMesh(child) });
            }
            else if(child.name == QLatin1StringView("constellation"))
            {
                this->groups.insert(id, &child);
                for(const NXmlElement& instance : child.children)
                {
                    used.insert(instance.GetAttribute(QLatin1StringView("objectid")));
                }
            }
        }
        for(const NXmlElement& child : model->children)
        {
            const QString id = child.GetAttribute(QLatin1StringView("id"));
            if((child.name == QLatin1StringView("object") || child.name == QLatin1StringView("constellation")) && !used.contains(id))
            {
                AddThing(id, NModelPlace(), 0);
            }
        }
        this->files.Finish();
    }

private:
    struct NObject
    {
        QString name;
        NModelMeshPtr mesh;
    };

    void AddMaterial(const NXmlElement& element)
    {
        NModelMaterial material;
        material.name = ReadName(element);
        const NXmlElement* const color = element.Find(QLatin1StringView("color"));
        if(color != nullptr)
        {
            material.color = ReadColor(*color);
            material.alpha = ReadPart(*color, QLatin1StringView("a"), 1);
        }
        const QString id = element.GetAttribute(QLatin1StringView("id"));
        this->materials.insert(id, this->files.AddMaterial(std::move(material)));
    }

    [[nodiscard]] NModelMeshPtr LoadMesh(const NXmlElement& object) const
    {
        auto mesh = std::make_shared<NModelMesh>();
        for(const NXmlElement& part : object.children)
        {
            if(part.name != QLatin1StringView("mesh"))
            {
                continue;
            }
            const quint32 first = static_cast<quint32>(mesh->points.size());
            for(const NXmlElement& child : part.children)
            {
                if(child.name == QLatin1StringView("vertices"))
                {
                    AddPoints(*mesh, child);
                }
                else if(child.name == QLatin1StringView("volume"))
                {
                    AddFaces(*mesh, child, first);
                }
            }
        }
        // Either all points have a color, or none.
        const bool hasColors = std::ranges::any_of(mesh->colors, [](const std::array<float, 3>& color)
                                                   {
                                                       return color[0] >= 0;
                                                   });
        for(std::array<float, 3>& color : mesh->colors)
        {
            color = color[0] < 0 ? std::array{ 1.0F, 1.0F, 1.0F } : color;
        }
        mesh->colors.resize(hasColors ? mesh->colors.size() : 0);
        return mesh;
    }

    static void AddPoints(NModelMesh& mesh, const NXmlElement& vertices)
    {
        for(const NXmlElement& vertex : vertices.children)
        {
            const NXmlElement* const place = vertex.Find(QLatin1StringView("coordinates"));
            if(vertex.name != QLatin1StringView("vertex") || place == nullptr)
            {
                continue;
            }
            mesh.points.push_back({ static_cast<float>(ReadPart(*place, QLatin1StringView("x"))), static_cast<float>(ReadPart(*place, QLatin1StringView("y"))), static_cast<float>(ReadPart(*place, QLatin1StringView("z"))) });
            const NXmlElement* const color = vertex.Find(QLatin1StringView("color"));
            const std::array<double, 3> parts = color == nullptr ? std::array{ -1.0, -1.0, -1.0 } : ReadColor(*color);
            mesh.colors.push_back({ static_cast<float>(parts[0]), static_cast<float>(parts[1]), static_cast<float>(parts[2]) });
        }
    }

    void AddFaces(NModelMesh& mesh, const NXmlElement& volume, quint32 first) const
    {
        const int material = this->materials.value(volume.GetAttribute(QLatin1StringView("materialid")), -1);
        for(const NXmlElement& triangle : volume.children)
        {
            if(triangle.name != QLatin1StringView("triangle"))
            {
                continue;
            }
            for(const QLatin1StringView corner : { QLatin1StringView("v1"), QLatin1StringView("v2"), QLatin1StringView("v3") })
            {
                bool isNumber = false;
                const quint32 point = triangle.GetChildText(corner).toUInt(&isNumber);
                if(!isNumber || point >= mesh.points.size() - first)
                {
                    ThrowDamaged();
                }
                mesh.corners.push_back({ first + point });
            }
            mesh.EndFace(material);
        }
    }

    // An object, or a group of other things
    void AddThing(const QString& id, const NModelPlace& place, int depth)
    {
        constexpr int MAX_DEPTH = 20;
        constexpr int MAX_COUNT = 100'000;
        const NXmlElement* const group = this->groups.value(id, nullptr);
        if(depth > MAX_DEPTH || this->count > MAX_COUNT)
        {
            ThrowDamaged();
        }
        this->count++;
        if(group == nullptr)
        {
            const NObject object = this->objects.value(id);
            if(object.mesh != nullptr && !object.mesh->points.empty())
            {
                this->files.AddMesh(object.name, [mesh = object.mesh]
                                    {
                                        return mesh;
                                    },
                                    place);
            }
            return;
        }
        for(const NXmlElement& instance : group->children)
        {
            if(instance.name == QLatin1StringView("instance"))
            {
                NModelPlace inner = NModelPlace::Move(ReadPart(instance, QLatin1StringView("deltax")), ReadPart(instance, QLatin1StringView("deltay")), ReadPart(instance, QLatin1StringView("deltaz")));
                inner = inner * NModelPlace::TurnAxis(2, ReadPart(instance, QLatin1StringView("rz")));
                inner = inner * NModelPlace::TurnAxis(1, ReadPart(instance, QLatin1StringView("ry")));
                inner = inner * NModelPlace::TurnAxis(0, ReadPart(instance, QLatin1StringView("rx")));
                AddThing(instance.GetAttribute(QLatin1StringView("objectid")), place * inner, depth + 1);
            }
        }
    }

    NModelFiles files;
    NXmlElement root;
    QHash<QString, int> materials;
    QHash<QString, NObject> objects;
    QHash<QString, const NXmlElement*> groups;
    int count = 0;
};

}

QStringList NAdditiveFormat::GetSuffixes() const
{
    return { QStringLiteral("amf") };
}

bool NAdditiveFormat::IsMatch(const NFileReader& file) const
{
    constexpr size_t HEAD_SIZE = 1024;
    const QByteArray head = file.Peek(0, HEAD_SIZE);
    const bool isMatch = (head.startsWith("<") || head.startsWith("\xEF\xBB\xBF<")) && head.contains("<amf");
    return isMatch;
}

NArchiveReaderPtr NAdditiveFormat::Open(const NFileReaderPtr& file) const
{
    auto reader = std::make_unique<NPackedReader>();
    Append(*reader, file);
    return reader;
}

void NAdditiveFormat::Append(NPackedReader& reader, const NFileReaderPtr& file)
{
    NAdditiveReader(reader, file).Read();
}

}
