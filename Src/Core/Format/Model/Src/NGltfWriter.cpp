#include "NGltfWriter.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include "NArchiveError.h"
#include "NByteBuilder.h"
#include "NModelInput.h"
#include "NModelText.h"
#include "NPackField.h"

namespace NoAdZip
{

namespace
{

constexpr size_t ALIGNMENT = 4;

class NGltfBuilder final
{
public:
    explicit NGltfBuilder(const NModelInput& model)
        : model(model)
    {
        AddMaterials();
        QJsonArray meshes;
        QJsonArray nodes;
        QJsonArray roots;
        for(const NModelInput::NMesh& mesh : model.GetMeshes())
        {
            QJsonArray parts;
            for(const NModelInput::NPart& part : NModelInput::MakeParts(mesh.shape))
            {
                parts.append(MakePart(part));
            }
            if(!parts.isEmpty())
            {
                roots.append(nodes.size());
                nodes.append(QJsonObject{ { QStringLiteral("name"), mesh.name }, { QStringLiteral("mesh"), meshes.size() } });
                meshes.append(QJsonObject{ { QStringLiteral("name"), mesh.name }, { QStringLiteral("primitives"), parts } });
            }
        }
        if(meshes.isEmpty())
        {
            ThrowUnsupported(model.GetMeshes().front().name); // only lines
        }
        this->root.insert(QStringLiteral("asset"), QJsonObject{ { QStringLiteral("version"), QStringLiteral("2.0") }, { QStringLiteral("generator"), QStringLiteral("NoAdZip") } });
        this->root.insert(QStringLiteral("scene"), 0);
        this->root.insert(QStringLiteral("scenes"), QJsonArray{ QJsonObject{ { QStringLiteral("nodes"), roots } } });
        this->root.insert(QStringLiteral("nodes"), nodes);
        this->root.insert(QStringLiteral("meshes"), meshes);
        this->root.insert(QStringLiteral("accessors"), this->accessors);
        this->root.insert(QStringLiteral("bufferViews"), this->views);
        this->data.Pad(ALIGNMENT);
    }

    // address: where the data is, or empty if it comes in the same file
    [[nodiscard]] QByteArray MakeText(const QString& address)
    {
        QJsonObject buffer{ { QStringLiteral("byteLength"), static_cast<qint64>(this->data.GetBytes().size()) } };
        if(!address.isEmpty())
        {
            buffer.insert(QStringLiteral("uri"), address);
        }
        this->root.insert(QStringLiteral("buffers"), QJsonArray{ buffer });
        const QByteArray text = QJsonDocument(this->root).toJson(address.isEmpty() ? QJsonDocument::Compact : QJsonDocument::Indented);
        return text;
    }

    [[nodiscard]] const std::vector<quint8>& GetData() const
    {
        return this->data.GetBytes();
    }

private:
    [[nodiscard]] qsizetype AddView(size_t start, int target)
    {
        QJsonObject view{ { QStringLiteral("buffer"), 0 }, { QStringLiteral("byteOffset"), static_cast<qint64>(start) }, { QStringLiteral("byteLength"), static_cast<qint64>(this->data.GetBytes().size() - start) } };
        if(target != 0)
        {
            view.insert(QStringLiteral("target"), target);
        }
        this->views.append(view);
        return this->views.size() - 1;
    }

    template <size_t SIZE>
    [[nodiscard]] qsizetype AddVectors(const std::vector<std::array<float, SIZE>>& vectors, bool hasLimits = false)
    {
        constexpr int FLOAT = 5126;
        constexpr int ARRAY = 34962;
        this->data.Pad(ALIGNMENT);
        const size_t start = this->data.GetBytes().size();
        std::array<float, SIZE> least = vectors.front();
        std::array<float, SIZE> most = vectors.front();
        for(const std::array<float, SIZE>& vector : vectors)
        {
            for(size_t axis = 0; axis < SIZE; axis++)
            {
                this->data.AddLe(std::bit_cast<quint32>(vector[axis]));
                least[axis] = std::min(least[axis], vector[axis]);
                most[axis] = std::max(most[axis], vector[axis]);
            }
        }
        QJsonObject accessor{ { QStringLiteral("bufferView"), AddView(start, ARRAY) }, { QStringLiteral("componentType"), FLOAT }, { QStringLiteral("count"), static_cast<qint64>(vectors.size()) }, { QStringLiteral("type"), QStringLiteral("VEC%1").arg(SIZE) } };
        if(hasLimits)
        {
            QJsonArray from;
            QJsonArray to;
            for(size_t axis = 0; axis < SIZE; axis++)
            {
                from.append(least[axis]);
                to.append(most[axis]);
            }
            accessor.insert(QStringLiteral("min"), from);
            accessor.insert(QStringLiteral("max"), to);
        }
        this->accessors.append(accessor);
        return this->accessors.size() - 1;
    }

    [[nodiscard]] qsizetype AddTriangles(const NModelInput::NPart& part)
    {
        constexpr int SHORT = 5123;
        constexpr int LONG = 5125;
        constexpr int ELEMENT_ARRAY = 34963;
        this->data.Pad(ALIGNMENT);
        const size_t start = this->data.GetBytes().size();
        const bool isShort = part.points.size() < std::numeric_limits<quint16>::max(); // the last number has a meaning of its own
        for(const quint32 index : part.triangles)
        {
            if(isShort)
            {
                this->data.AddLe(static_cast<quint16>(index));
            }
            else
            {
                this->data.AddLe(index);
            }
        }
        this->accessors.append(QJsonObject{ { QStringLiteral("bufferView"), AddView(start, ELEMENT_ARRAY) }, { QStringLiteral("componentType"), isShort ? SHORT : LONG }, { QStringLiteral("count"), static_cast<qint64>(part.triangles.size()) }, { QStringLiteral("type"), QStringLiteral("SCALAR") } });
        return this->accessors.size() - 1;
    }

    [[nodiscard]] QJsonObject MakePart(const NModelInput::NPart& part)
    {
        QJsonObject attributes{ { QStringLiteral("POSITION"), AddVectors(part.points, true) } };
        if(!part.normals.empty())
        {
            std::vector<std::array<float, 3>> normals = part.normals;
            for(std::array<float, 3>& normal : normals)
            {
                // The length has to be 1.
                const float length = std::sqrt(normal[0] * normal[0] + normal[1] * normal[1] + normal[2] * normal[2]);
                constexpr float TOLERANCE = 0.0005F;
                if(!(length > 0))
                {
                    normal = { 0, 0, 1 };
                }
                else if(std::abs(length - 1) > TOLERANCE)
                {
                    normal = { normal[0] / length, normal[1] / length, normal[2] / length };
                }
            }
            attributes.insert(QStringLiteral("NORMAL"), AddVectors(normals));
        }
        if(!part.coords.empty())
        {
            attributes.insert(QStringLiteral("TEXCOORD_0"), AddVectors(NModelText::TurnCoords(part.coords)));
        }
        if(!part.colors.empty())
        {
            attributes.insert(QStringLiteral("COLOR_0"), AddVectors(part.colors));
        }
        QJsonObject result{ { QStringLiteral("attributes"), attributes }, { QStringLiteral("indices"), AddTriangles(part) } };
        if(part.material != NModelInput::NONE)
        {
            result.insert(QStringLiteral("material"), part.material);
        }
        return result;
    }

    void AddMaterials()
    {
        QJsonArray images;
        QJsonArray textures;
        for(const NModelInput::NImage& image : this->model.GetImages())
        {
            if(image.mimeType.isEmpty())
            {
                ThrowUnsupported(image.name + QStringLiteral(" (PNG, JPEG)"));
            }
            this->data.Pad(ALIGNMENT);
            const size_t start = this->data.GetBytes().size();
            this->data.AddBytes(image.data);
            textures.append(QJsonObject{ { QStringLiteral("source"), images.size() } });
            images.append(QJsonObject{ { QStringLiteral("name"), image.name }, { QStringLiteral("mimeType"), QString::fromLatin1(image.mimeType) }, { QStringLiteral("bufferView"), AddView(start, 0) } });
        }
        QJsonArray materials;
        for(const NModelInput::NMaterial& material : this->model.GetMaterials())
        {
            QJsonObject surface{ { QStringLiteral("metallicFactor"), 0 }, { QStringLiteral("baseColorFactor"), QJsonArray{ material.color[0], material.color[1], material.color[2], material.alpha } } };
            if(material.image != NModelInput::NONE)
            {
                surface.insert(QStringLiteral("baseColorTexture"), QJsonObject{ { QStringLiteral("index"), material.image } });
            }
            QJsonObject item{ { QStringLiteral("name"), material.name }, { QStringLiteral("pbrMetallicRoughness"), surface } };
            if(material.alpha < 1)
            {
                item.insert(QStringLiteral("alphaMode"), QStringLiteral("BLEND"));
            }
            materials.append(item);
        }
        // Empty lists are not allowed.
        for(const auto& [name, list] : { std::pair(QStringLiteral("images"), images), std::pair(QStringLiteral("textures"), textures), std::pair(QStringLiteral("materials"), materials) })
        {
            if(!list.isEmpty())
            {
                this->root.insert(name, list);
            }
        }
    }

    const NModelInput& model;
    QJsonObject root;
    QJsonArray accessors;
    QJsonArray views;
    NByteBuilder data;
};

}

std::vector<quint8> NGltfWriter::MakeBinary(QByteArray text, std::span<const quint8> data)
{
    constexpr quint32 VERSION = 2;
    constexpr quint64 HEADER_SIZE = 12;
    constexpr quint64 PART_HEADER_SIZE = 8;
    text = text.leftJustified((text.size() + static_cast<qsizetype>(ALIGNMENT) - 1) / static_cast<qsizetype>(ALIGNMENT) * static_cast<qsizetype>(ALIGNMENT), ' ');
    NByteBuilder out;
    out.AddBytes(QByteArrayLiteral("glTF"));
    out.AddLe(VERSION);
    out.AddLe(NPackField::Fit<quint32>(HEADER_SIZE + PART_HEADER_SIZE * 2 + static_cast<quint64>(text.size()) + data.size()));
    out.AddLe(static_cast<quint32>(text.size()));
    out.AddBytes(QByteArrayLiteral("JSON"));
    out.AddBytes(text);
    out.AddLe(static_cast<quint32>(data.size()));
    out.AddBytes(QByteArrayLiteral("BIN\0"));
    out.AddBytes(data);
    return out.GetBytes();
}

std::vector<quint8> NGltfWriter::MakeBinary(const NModelInput& model)
{
    NGltfBuilder scene(model);
    const QByteArray text = scene.MakeText({});
    std::vector<quint8> file = MakeBinary(text, scene.GetData());
    return file;
}

QStringList NGltfWriter::GetSuffixes() const
{
    return { QStringLiteral("glb"), QStringLiteral("gltf") };
}

void NGltfWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    const NModelInput model(job, input);
    if(job.suffix == QLatin1StringView("glb"))
    {
        out.Write(MakeBinary(model));
    }
    else
    {
        NGltfBuilder scene(model);
        const std::vector<quint8>& data = scene.GetData();
        const QByteArray bytes = QByteArray::fromRawData(reinterpret_cast<const char*>(data.data()), static_cast<qsizetype>(data.size()));
        out.Write(scene.MakeText(QStringLiteral("data:application/octet-stream;base64,") + QString::fromLatin1(bytes.toBase64())));
    }
}

}
