#include "NOgreFormat.h"

#include "NByteParser.h"
#include "NDocumentFiles.h"
#include "NGamePack.h"
#include "NModelFiles.h"
#include "NNameDecoder.h"
#include "NXmlElement.h"

namespace NoAdZip
{

namespace
{

constexpr QByteArrayView MAGIC("\x00\x10[MeshSerializer_v", 19);
constexpr quint64 CHUNK_SIZE = 6; // of the header of a chunk

// The points of one part, or the ones that the parts share
struct NGeometry
{
    NModelMesh mesh; // without faces
};

// How the numbers of the faces are used
enum class NOperation
{
    POINTS = 1,
    LINES = 2,
    LINE_STRIP = 3,
    TRIANGLES = 4,
    STRIP = 5,
    FAN = 6
};

struct NPart
{
    QString material;
    bool isShared = false;
    std::vector<quint32> indices;
    std::optional<NGeometry> geometry;
    NOperation operation = NOperation::TRIANGLES;
};

void AddFace(NModelMesh& mesh, std::initializer_list<quint32> points, int material)
{
    for(const quint32 point : points)
    {
        if(point >= mesh.points.size())
        {
            ThrowDamaged();
        }
        mesh.corners.push_back({ point, point, point });
    }
    mesh.EndFace(material);
}

[[nodiscard]] NModelMesh MakeMesh(const NPart& part, const NGeometry& shared, int material)
{
    const std::vector<quint32>& indices = part.indices;
    NModelMesh mesh = part.geometry.has_value() ? part.geometry->mesh : NModelMesh();
    QHash<quint32, quint32> numbers;
    // Each file has only the points that it needs.
    const auto get = [&part, &shared, &mesh, &numbers](quint32 index)
    {
        if(!part.isShared)
        {
            return index;
        }
        const auto known = numbers.constFind(index);
        if(known != numbers.cend())
        {
            return *known;
        }
        if(index >= shared.mesh.points.size())
        {
            ThrowDamaged();
        }
        const quint32 added = static_cast<quint32>(mesh.points.size());
        numbers.insert(index, added);
        mesh.points.push_back(shared.mesh.points[index]);
        const auto copy = [index](const auto& from, auto& to)
        {
            if(index < from.size())
            {
                to.push_back(from[index]);
            }
        };
        copy(shared.mesh.normals, mesh.normals);
        copy(shared.mesh.coords, mesh.coords);
        return added;
    };
    const bool isList = part.operation == NOperation::POINTS || part.operation == NOperation::LINES || part.operation == NOperation::TRIANGLES;
    const size_t size = part.operation == NOperation::POINTS ? 1 : part.operation == NOperation::LINES || part.operation == NOperation::LINE_STRIP ? 2
                                                                                                                                                   : 3;
    for(size_t start = 0; start + size <= indices.size(); start += isList ? size : 1)
    {
        if(size == 1)
        {
            AddFace(mesh, { get(indices[start]) }, material);
        }
        else if(size == 2)
        {
            AddFace(mesh, { get(indices[start]), get(indices[start + 1]) }, material);
        }
        else
        {
            const size_t first = part.operation == NOperation::FAN ? 0 : start;
            const size_t turn = part.operation == NOperation::STRIP ? start % 2 : 0;
            const quint32 corner = get(indices[first + turn]);
            const quint32 next = get(indices[start + 1 - turn]);
            AddFace(mesh, { corner, next, get(indices[start + 2]) }, material);
        }
    }
    return mesh;
}

void AddParts(NModelFiles& files, const std::vector<NPart>& parts, const NGeometry& shared, const QHash<int, QString>& names)
{
    QHash<QString, int> materials;
    for(size_t number = 0; number < parts.size(); number++)
    {
        const NPart& part = parts[number];
        if(!materials.contains(part.material))
        {
            NModelMaterial material;
            material.name = part.material; // its colors are in a file of their own
            materials.insert(part.material, files.AddMaterial(std::move(material)));
        }
        files.AddMesh(names.value(static_cast<int>(number)), MakeMesh(part, shared, materials.value(part.material)));
    }
    files.Finish();
}

class NBinaryReader final
{
public:
    explicit NBinaryReader(const QByteArray& data)
        : parser(data)
        , size(static_cast<quint64>(data.size()))
    {
    }

    void Read(NModelFiles& files)
    {
        constexpr quint16 MESH = 0x3000;
        static_cast<void>(this->parser.ReadLe16()); // the header is the only chunk without a size
        const QByteArray version = ReadLine();
        const bool isKnown = version.startsWith("[MeshSerializer_v1.");
        if(!isKnown)
        {
            ThrowUnsupported(QString::fromLatin1(version));
        }
        while(const std::optional<quint16> kind = ReadChunk(this->size))
        {
            if(*kind == MESH)
            {
                this->parser.Skip(1); // whether it moves
                ReadMesh();
            }
            else
            {
                SkipChunk();
            }
        }
        AddParts(files, this->parts, this->shared, this->names);
    }

private:
    [[nodiscard]] QByteArray ReadLine()
    {
        constexpr qsizetype MAX_SIZE = 4096;
        QByteArray line;
        while(true)
        {
            const char letter = static_cast<char>(this->parser.ReadU8());
            if(letter == '\n')
            {
                break;
            }
            if(line.size() > MAX_SIZE)
            {
                ThrowDamaged();
            }
            line += letter;
        }
        return line;
    }

    // Old versions store sizes that are wrong, so chunks are only skipped when nothing is known about them.
    [[nodiscard]] std::optional<quint16> ReadChunk(quint64 end)
    {
        std::optional<quint16> kind;
        this->chunkStart = this->parser.GetPos();
        if(this->chunkStart + CHUNK_SIZE <= end)
        {
            kind = this->parser.ReadLe16();
            this->chunkSize = this->parser.ReadLe32();
        }
        return kind;
    }

    void SkipChunk()
    {
        const quint64 end = this->chunkStart + std::max<quint64>(this->chunkSize, CHUNK_SIZE);
        this->parser.Seek(std::min(end, this->size));
    }

    void ReadMesh()
    {
        constexpr quint16 PART = 0x4000;
        constexpr quint16 GEOMETRY = 0x5000;
        constexpr quint16 NAMES = 0xA000;
        constexpr quint16 NAME = 0xA100;
        while(const std::optional<quint16> kind = ReadChunk(this->size))
        {
            if(*kind == PART)
            {
                ReadPart();
            }
            else if(*kind == GEOMETRY)
            {
                this->shared = ReadGeometry();
            }
            else if(*kind == NAME)
            {
                const int number = this->parser.ReadLe16();
                this->names.insert(number, NNameDecoder::Decode(ReadLine()));
            }
            else if(*kind != NAMES) // which only holds the names
            {
                SkipChunk();
            }
        }
    }

    void ReadPart()
    {
        constexpr quint16 GEOMETRY = 0x5000;
        constexpr quint16 OPERATION = 0x4010;
        constexpr quint16 BONES = 0x4100;
        constexpr quint16 TEXTURE = 0x4200;
        NPart part;
        part.material = NNameDecoder::Decode(ReadLine());
        part.isShared = this->parser.ReadU8() != 0;
        const quint32 count = this->parser.ReadLe32();
        const bool isLarge = this->parser.ReadU8() != 0;
        NGamePack::CheckCount(count, isLarge ? sizeof(quint32) : sizeof(quint16), this->parser.GetLeft());
        for(quint32 number = 0; number < count; number++)
        {
            part.indices.push_back(isLarge ? this->parser.ReadLe32() : this->parser.ReadLe16());
        }
        while(const std::optional<quint16> kind = ReadChunk(this->size))
        {
            if(*kind == GEOMETRY && !part.isShared && !part.geometry.has_value())
            {
                part.geometry = ReadGeometry();
            }
            else if(*kind == OPERATION)
            {
                part.operation = static_cast<NOperation>(this->parser.ReadLe16());
            }
            else if(*kind == BONES || *kind == TEXTURE)
            {
                SkipChunk();
            }
            else
            {
                this->parser.Seek(this->chunkStart);
                break;
            }
        }
        this->parts.push_back(std::move(part));
    }

    struct NField
    {
        quint16 buffer = 0;
        quint16 kind = 0;
        quint16 meaning = 0;
        quint16 offset = 0;
        quint16 number = 0;
    };

    [[nodiscard]] NGeometry ReadGeometry()
    {
        constexpr quint16 FIELDS = 0x5100;
        constexpr quint16 FIELD = 0x5110;
        constexpr quint16 BUFFER = 0x5200;
        constexpr quint16 BUFFER_DATA = 0x5210;
        NGeometry geometry;
        const quint32 count = this->parser.ReadLe32();
        std::vector<NField> fields;
        while(const std::optional<quint16> kind = ReadChunk(this->size))
        {
            if(*kind == FIELD)
            {
                NField field;
                field.buffer = this->parser.ReadLe16();
                field.kind = this->parser.ReadLe16();
                field.meaning = this->parser.ReadLe16();
                field.offset = this->parser.ReadLe16();
                field.number = this->parser.ReadLe16();
                fields.push_back(field);
            }
            else if(*kind == BUFFER)
            {
                const quint16 number = this->parser.ReadLe16();
                const quint16 step = this->parser.ReadLe16();
                if(ReadChunk(this->size) != BUFFER_DATA)
                {
                    ThrowDamaged();
                }
                NGamePack::CheckCount(count, step, this->parser.GetLeft());
                const QByteArray data = this->parser.ReadBytes(quint64{ count } * step);
                for(const NField& field : fields)
                {
                    if(field.buffer == number)
                    {
                        ReadField(geometry.mesh, field, data, count, step);
                    }
                }
            }
            else if(*kind != FIELDS)
            {
                this->parser.Seek(this->chunkStart);
                break;
            }
        }
        return geometry;
    }

    static void ReadField(NModelMesh& mesh, const NField& field, const QByteArray& data, quint32 count, quint16 step)
    {
        constexpr quint16 POSITION = 1;
        constexpr quint16 NORMAL = 4;
        constexpr quint16 COORD = 7;
        constexpr quint16 TWO_FLOATS = 1;
        constexpr quint16 THREE_FLOATS = 2;
        NByteParser parser(data);
        const auto read = [&parser]
        {
            return std::bit_cast<float>(parser.ReadLe32());
        };
        const bool isVector = (field.meaning == POSITION || field.meaning == NORMAL) && field.kind == THREE_FLOATS;
        const bool isCoord = field.meaning == COORD && field.number == 0 && (field.kind == TWO_FLOATS || field.kind == THREE_FLOATS);
        for(quint32 number = 0; number < count && (isVector || isCoord); number++)
        {
            parser.Seek(quint64{ number } * step + field.offset);
            const float first = read();
            const float second = read();
            if(isCoord)
            {
                mesh.coords.push_back({ first, 1 - second });
            }
            else
            {
                (field.meaning == POSITION ? mesh.points : mesh.normals).push_back({ first, second, read() });
            }
        }
    }

    NByteParser parser;
    quint64 size = 0;
    quint64 chunkStart = 0;
    quint64 chunkSize = 0;
    std::vector<NPart> parts;
    NGeometry shared;
    QHash<int, QString> names;
};

[[nodiscard]] NGeometry ReadXmlGeometry(const NXmlElement& element)
{
    NGeometry geometry;
    const auto readVector = [](const NXmlElement& vector)
    {
        return std::array{ static_cast<float>(vector.GetDecimal(QLatin1StringView("x"))), static_cast<float>(vector.GetDecimal(QLatin1StringView("y"))), static_cast<float>(vector.GetDecimal(QLatin1StringView("z"))) };
    };
    for(const NXmlElement& buffer : element.children)
    {
        if(buffer.name != QLatin1StringView("vertexbuffer"))
        {
            continue;
        }
        const bool isFirst = geometry.mesh.coords.empty(); // other buffers can have more layers of textures
        for(const NXmlElement& vertex : buffer.children)
        {
            const NXmlElement* const place = vertex.Find(QLatin1StringView("position"));
            const NXmlElement* const normal = vertex.Find(QLatin1StringView("normal"));
            const NXmlElement* const coord = vertex.Find(QLatin1StringView("texcoord"));
            if(place != nullptr)
            {
                geometry.mesh.points.push_back(readVector(*place));
            }
            if(normal != nullptr)
            {
                geometry.mesh.normals.push_back(readVector(*normal));
            }
            if(coord != nullptr && isFirst)
            {
                geometry.mesh.coords.push_back({ static_cast<float>(coord->GetDecimal(QLatin1StringView("u"))), static_cast<float>(1 - coord->GetDecimal(QLatin1StringView("v"))) });
            }
        }
    }
    return geometry;
}

[[nodiscard]] NOperation GetOperation(const QString& name)
{
    static const QHash<QString, NOperation> NAMES{ { QStringLiteral("point_list"), NOperation::POINTS },
                                                   { QStringLiteral("line_list"), NOperation::LINES },
                                                   { QStringLiteral("line_strip"), NOperation::LINE_STRIP },
                                                   { QStringLiteral("triangle_strip"), NOperation::STRIP },
                                                   { QStringLiteral("triangle_fan"), NOperation::FAN } };
    const NOperation operation = NAMES.value(name, NOperation::TRIANGLES);
    return operation;
}

void ReadXml(NModelFiles& files, const QByteArray& data)
{
    const NXmlElement root = NXmlElement::ReadTree(data);
    const NXmlElement* const model = root.Find(QLatin1StringView("mesh"));
    const NXmlElement* const list = model == nullptr ? nullptr : model->Find(QLatin1StringView("submeshes"));
    if(list == nullptr)
    {
        ThrowDamaged();
    }
    const NXmlElement* const common = model->Find(QLatin1StringView("sharedgeometry"));
    const NGeometry shared = common == nullptr ? NGeometry() : ReadXmlGeometry(*common);
    std::vector<NPart> parts;
    for(const NXmlElement& child : list->children)
    {
        if(child.name != QLatin1StringView("submesh"))
        {
            continue;
        }
        NPart part;
        part.material = child.GetAttribute(QLatin1StringView("material"));
        part.isShared = child.GetAttribute(QLatin1StringView("usesharedvertices")) != QLatin1StringView("false");
        part.operation = GetOperation(child.GetAttribute(QLatin1StringView("operationtype")));
        const NXmlElement* const geometry = child.Find(QLatin1StringView("geometry"));
        if(geometry != nullptr)
        {
            part.geometry = ReadXmlGeometry(*geometry);
        }
        const NXmlElement* const faces = child.Find(QLatin1StringView("faces"));
        for(size_t number = 0; faces != nullptr && number < faces->children.size(); number++)
        {
            for(const QLatin1StringView corner : { QLatin1StringView("v1"), QLatin1StringView("v2"), QLatin1StringView("v3") })
            {
                if(faces->children[number].attributes.hasAttribute(corner)) // the next ones of a strip have only one
                {
                    part.indices.push_back(static_cast<quint32>(faces->children[number].GetNumber(corner, NModelMesh::NONE)));
                }
            }
        }
        parts.push_back(std::move(part));
    }
    QHash<int, QString> names;
    const NXmlElement* const nameList = model->Find(QLatin1StringView("submeshnames"));
    for(size_t number = 0; nameList != nullptr && number < nameList->children.size(); number++)
    {
        const NXmlElement& name = nameList->children[number];
        names.insert(static_cast<int>(name.GetNumber(QLatin1StringView("index"), 0)), name.GetAttribute(QLatin1StringView("name")));
    }
    AddParts(files, parts, shared, names);
}

[[nodiscard]] bool IsXml(const QByteArray& head)
{
    // Other formats have an element with the same name.
    const qsizetype start = head.indexOf("<mesh>");
    const bool isXml = head.trimmed().startsWith('<') && start >= 0 && (head.indexOf("<sharedgeometry", start) >= 0 || head.indexOf("<submeshes", start) >= 0);
    return isXml;
}

}

QStringList NOgreFormat::GetSuffixes() const
{
    return { QStringLiteral("mesh"), QStringLiteral("mesh.xml") };
}

bool NOgreFormat::IsMatch(const NFileReader& file) const
{
    constexpr size_t HEAD_SIZE = 1024;
    const QByteArray head = file.Peek(0, HEAD_SIZE);
    const bool isMatch = head.startsWith(MAGIC) || IsXml(head);
    return isMatch;
}

NArchiveReaderPtr NOgreFormat::Open(const NFileReaderPtr& file) const
{
    const QByteArray data = NDocumentFiles::Read(*file);
    auto reader = std::make_unique<NPackedReader>();
    NModelFiles files(*reader);
    if(data.startsWith(MAGIC))
    {
        NBinaryReader(data).Read(files);
    }
    else
    {
        ReadXml(files, data);
    }
    return reader;
}

}
