#include "NRhinoFormat.h"

#include "NArchiveError.h"
#include "NByteBuilder.h"
#include "NByteParser.h"
#include "NDocumentFiles.h"
#include "NGamePack.h"
#include "NMemorySource.h"
#include "NModelFiles.h"

namespace NoAdZip
{

namespace
{

constexpr QByteArrayView MAGIC("3D Geometry File Format ");
constexpr quint64 HEAD_SIZE = 32;
constexpr quint32 OBJECT_TABLE = 0x10000013;
constexpr quint32 PROPERTY_TABLE = 0x10000014;
constexpr quint32 OBJECT = 0x20008070;
constexpr quint32 MATERIAL_TABLE = 0x10000010;
constexpr quint32 MATERIAL = 0x20008040;
constexpr quint32 ATTRIBUTES = 0x02008072;
constexpr quint32 DETAILS = 0x40008000;
constexpr quint32 PREVIEW = 0x20008025;
constexpr quint32 CLASS_DATA = 0x0002FFFC;
// How meshes are marked, wherever they are in an object
constexpr QByteArrayView MATERIAL_CLASS("\xBC\xDB\xB5\x60\x60\xE6\xD3\x11\xBF\xE4\x00\x10\x83\x01\x22\xF0", 16);
constexpr QByteArrayView TEXTURE_CLASS("\x6D\x10\xFF\xD6\x9B\x32\x29\x4F\x97\xE2\xFD\x28\x2A\x61\x80\x20", 16);
constexpr quint64 ID_SIZE = 16;
constexpr QByteArrayView MESH_CLASS("\xE4\xD4\xD7\x4E\x47\xE9\xD3\x11\xBF\xE5\x00\x10\x83\x01\x22\xF0", 16);

struct NChunk
{
    quint32 code = 0;
    NExtent data;
};

[[nodiscard]] float ReadFloat(NByteParser& parser)
{
    return std::bit_cast<float>(parser.ReadLe32());
}

class NRhinoFile final
{
public:
    explicit NRhinoFile(const NFileReaderPtr& file)
        : data(NDocumentFiles::Read(*file))
    {
        constexpr int LONG_SIZE_VERSION = 50;
        this->hasLongSizes = this->data.mid(MAGIC.size(), HEAD_SIZE - MAGIC.size()).trimmed().toInt() >= LONG_SIZE_VERSION;
    }

    // The chunks one after another. Small ones have no data: their size is a value.
    [[nodiscard]] std::vector<NChunk> ReadChunks(const NExtent& parent) const
    {
        constexpr quint32 VALUE_BIT = 0x80000000;
        const quint64 headSize = sizeof(quint32) + (this->hasLongSizes ? sizeof(quint64) : sizeof(quint32));
        std::vector<NChunk> chunks;
        quint64 pos = parent.offset;
        const quint64 end = parent.offset + parent.size;
        while(pos + headSize <= end)
        {
            NByteParser parser = Open(pos);
            NChunk chunk;
            chunk.code = parser.ReadLe32();
            const quint64 size = ReadSize(parser);
            chunk.data = { pos + headSize, (chunk.code & VALUE_BIT) != 0 ? 0 : size };
            if(chunk.data.size > end - chunk.data.offset)
            {
                break;
            }
            pos = chunk.data.offset + chunk.data.size;
            chunks.push_back(chunk);
        }
        return chunks;
    }

    [[nodiscard]] std::vector<NChunk> ReadAll() const
    {
        const std::vector<NChunk> chunks = ReadChunks({ HEAD_SIZE, static_cast<quint64>(this->data.size()) - HEAD_SIZE });
        return chunks;
    }

    // Where the data of all things of a class start. Curved surfaces have one mesh for each side.
    [[nodiscard]] std::vector<quint64> FindObjects(const NExtent& object, QByteArrayView classId) const
    {
        constexpr quint64 CHECKSUM_SIZE = 4;
        std::vector<quint64> starts;
        const QByteArrayView view = QByteArrayView(this->data).sliced(static_cast<qsizetype>(object.offset), static_cast<qsizetype>(object.size));
        for(qsizetype place = view.indexOf(classId); place >= 0; place = view.indexOf(classId, place + 1))
        {
            const quint64 start = object.offset + static_cast<quint64>(place + classId.size()) + CHECKSUM_SIZE;
            NByteParser parser = Open(start);
            if(parser.GetLeft() > sizeof(quint32) + sizeof(quint64) && parser.ReadLe32() == CLASS_DATA)
            {
                static_cast<void>(ReadSize(parser));
                starts.push_back(parser.GetPos());
            }
        }
        return starts;
    }

    struct NAttributes
    {
        QString name;
        int material = -1;
    };

    [[nodiscard]] NAttributes ReadAttributes(const NExtent& place) const
    {
        constexpr int VERSION_SHIFT = 4;
        constexpr quint64 UNUSED_SIZE = 32;
        constexpr quint8 FIELD_NAME = 1;
        constexpr quint8 FIELD_ADDRESS = 2;
        constexpr quint8 FIELD_LINES = 3;
        constexpr quint8 FIELD_MATERIAL = 4;
        NByteParser parser = Open(place.offset);
        NAttributes attributes;
        const int version = parser.ReadU8() >> VERSION_SHIFT;
        parser.Skip(ID_SIZE + sizeof(quint32)); // and the layer
        if(version == 1)
        {
            attributes.material = static_cast<qint32>(parser.ReadLe32());
            parser.Skip(UNUSED_SIZE);
            attributes.name = ReadText(parser);
        }
        else if(version == 2)
        {
            // Only fields with unusual values are there, sorted by their numbers.
            quint8 field = parser.ReadU8();
            while(field >= FIELD_NAME && field <= FIELD_MATERIAL)
            {
                if(field == FIELD_NAME || field == FIELD_ADDRESS)
                {
                    const QString text = ReadText(parser);
                    attributes.name = field == FIELD_NAME ? text : attributes.name;
                }
                else
                {
                    const qint32 number = static_cast<qint32>(parser.ReadLe32());
                    attributes.material = field == FIELD_LINES ? attributes.material : number;
                }
                field = parser.ReadU8();
            }
        }
        return attributes;
    }

    [[nodiscard]] NModelMaterial ReadMaterial(const NExtent& place) const
    {
        constexpr quint8 OLD_VERSION = 1;
        constexpr int VERSION_SHIFT = 4;
        constexpr quint64 COLOR_SIZE = 4;
        NModelMaterial material;
        const std::vector<quint64> starts = FindObjects(place, MATERIAL_CLASS);
        if(starts.empty())
        {
            return material;
        }
        NByteParser parser = Open(starts.front());
        const quint8 version = parser.ReadU8() >> VERSION_SHIFT;
        const auto readColor = [&parser, &material]
        {
            constexpr double MAX_COLOR = 255;
            for(double& part : material.color)
            {
                part = parser.ReadU8() / MAX_COLOR;
            }
            parser.Skip(1);
        };
        const auto readAlpha = [&parser, &material]
        {
            const double hidden = std::bit_cast<double>(parser.ReadLe64());
            material.alpha = hidden >= 0 && hidden <= 1 ? 1 - hidden : 1;
        };
        if(version == OLD_VERSION)
        {
            constexpr quint64 UNUSED_SIZE = 28;
            constexpr quint64 PICTURE_SIZE = 68 - sizeof(quint32);
            parser.Skip(COLOR_SIZE);
            readColor();
            parser.Skip(2 * COLOR_SIZE + sizeof(double));
            readAlpha();
            parser.Skip(UNUSED_SIZE);
            material.texture = GetFileName(ReadText(parser));
            parser.Skip(PICTURE_SIZE);
            material.name = ReadText(parser);
            return material;
        }
        parser.Seek(starts.front() + (version == 0 ? 0 : 1)); // new files have no version here
        constexpr quint64 VERSION_SIZE = 2 * sizeof(quint32);
        const auto openDetails = [this, &parser]
        {
            const quint64 size = parser.ReadLe32() == DETAILS ? ReadSize(parser) : 0;
            const quint64 end = parser.GetPos() + size;
            parser.Skip(VERSION_SIZE);
            return end;
        };
        static_cast<void>(openDetails());
        NByteParser next = parser;
        if(next.ReadLe32() == DETAILS) // since version 6, the name is in a part of its own
        {
            const quint64 end = openDetails();
            parser.Skip(sizeof(quint32) + ID_SIZE + sizeof(quint32));
            material.name = ReadText(parser);
            parser.Seek(end);
        }
        else
        {
            parser.Skip(ID_SIZE + sizeof(quint32));
            material.name = ReadText(parser);
        }
        parser.Skip(ID_SIZE + COLOR_SIZE);
        readColor();
        parser.Skip(4 * COLOR_SIZE + 3 * sizeof(double));
        readAlpha();
        for(const quint64 start : FindObjects(place, TEXTURE_CLASS))
        {
            constexpr quint32 KIND_PICTURE = 1;
            parser.Seek(start);
            static_cast<void>(openDetails());
            parser.Skip(ID_SIZE + sizeof(quint32));
            const QString path = ReadText(parser);
            parser.Skip(sizeof(quint8)); // if it is on
            if(material.texture.isEmpty() && parser.ReadLe32() == KIND_PICTURE)
            {
                material.texture = GetFileName(path);
            }
        }
        return material;
    }

    // material: the number of the material of all faces
    void ReadMesh(quint64 start, NModelMesh& mesh, int material) const
    {
        constexpr quint8 VERSION = 3;
        constexpr int VERSION_SHIFT = 4;
        constexpr quint64 DOMAIN_SIZE = sizeof(double) * 10 + sizeof(float) * 16;
        constexpr int CURVATURE_COUNT = 4;
        NByteParser parser = Open(start);
        const quint8 version = parser.ReadU8() >> VERSION_SHIFT;
        if(version != VERSION)
        {
            ThrowUnsupported(QStringLiteral("Mesh %1").arg(version));
        }
        const quint32 pointCount = parser.ReadLe32();
        const quint32 faceCount = parser.ReadLe32();
        parser.Skip(DOMAIN_SIZE + sizeof(quint32)); // the ranges of the values, and if the mesh is closed
        for(int part = 0; part <= CURVATURE_COUNT; part++)
        {
            if(parser.ReadU8() != 0) // settings, and four lists about the curvature
            {
                parser.Skip(sizeof(quint32));
                parser.Skip(ReadSize(parser));
            }
        }

        const quint32 indexSize = parser.ReadLe32();
        if(indexSize != sizeof(quint8) && indexSize != sizeof(quint16) && indexSize != sizeof(quint32))
        {
            ThrowDamaged();
        }
        constexpr quint32 CORNERS = 4;
        NGamePack::CheckCount(faceCount, quint64{ indexSize } * CORNERS, parser.GetLeft());
        std::vector<std::array<quint32, CORNERS>> faces(faceCount);
        for(std::array<quint32, CORNERS>& face : faces)
        {
            for(quint32& point : face)
            {
                point = indexSize == sizeof(quint8) ? parser.ReadU8() : indexSize == sizeof(quint16) ? parser.ReadLe16()
                                                                                                     : parser.ReadLe32();
                if(point >= pointCount)
                {
                    ThrowDamaged();
                }
            }
        }
        const quint32 pointStart = static_cast<quint32>(mesh.points.size());
        const quint32 normalStart = static_cast<quint32>(mesh.normals.size());
        const quint32 coordStart = static_cast<quint32>(mesh.coords.size());
        ReadVectors<3>(parser, mesh.points);
        ReadVectors<3>(parser, mesh.normals);
        ReadVectors<2>(parser, mesh.coords);
        static_cast<void>(ReadBuffer(parser)); // the curvature
        ReadColors(parser, mesh);
        if(mesh.points.size() - pointStart < pointCount)
        {
            ThrowDamaged();
        }
        const bool hasNormals = mesh.normals.size() - normalStart >= pointCount;
        const bool hasCoords = mesh.coords.size() - coordStart >= pointCount;
        for(const std::array<quint32, CORNERS>& face : faces)
        {
            const size_t size = face[2] == face[3] ? CORNERS - 1 : CORNERS;
            for(size_t corner = 0; corner < size; corner++)
            {
                const quint32 point = face[corner];
                mesh.corners.push_back({ point + pointStart, hasCoords ? point + coordStart : NModelMesh::NONE, hasNormals ? point + normalStart : NModelMesh::NONE });
            }
            mesh.EndFace(material);
        }
    }

    // A picture of Windows without its file header, which is added here
    [[nodiscard]] QByteArray ReadPicture(const NExtent& place) const
    {
        constexpr quint64 FILE_HEAD_SIZE = 14;
        constexpr quint64 INFO_SIZE = 40;
        constexpr quint64 BITS_PLACE = 14;
        constexpr quint64 COLORS_PLACE = 32;
        constexpr quint16 MAX_TABLE_BITS = 8;
        NByteParser parser = Open(place.offset);
        const QByteArray info = parser.ReadBytes(INFO_SIZE);
        const QByteArray pixels = ReadBuffer(parser);
        NByteParser fields(info);
        fields.Seek(BITS_PLACE);
        const quint16 bits = fields.ReadLe16();
        fields.Seek(COLORS_PLACE);
        const quint32 used = fields.ReadLe32();
        const quint64 colorCount = used == 0 && bits <= MAX_TABLE_BITS ? 1ULL << bits : used;
        NByteBuilder picture;
        picture.AddBytes(QByteArray("BM"));
        picture.AddLe(static_cast<quint32>(FILE_HEAD_SIZE + INFO_SIZE + static_cast<quint64>(pixels.size())));
        picture.AddLe(quint32{ 0 });
        picture.AddLe(static_cast<quint32>(FILE_HEAD_SIZE + INFO_SIZE + colorCount * sizeof(quint32)));
        picture.AddBytes(info);
        picture.AddBytes(pixels);
        const std::vector<quint8>& bytes = picture.GetBytes();
        return pixels.isEmpty() ? QByteArray() : QByteArray(reinterpret_cast<const char*>(bytes.data()), static_cast<qsizetype>(bytes.size()));
    }

private:
    [[nodiscard]] NByteParser Open(quint64 pos) const
    {
        NByteParser parser(this->data);
        parser.Seek(pos);
        return parser;
    }

    [[nodiscard]] quint64 ReadSize(NByteParser& parser) const
    {
        const quint64 size = this->hasLongSizes ? parser.ReadLe64() : parser.ReadLe32();
        return size;
    }

    // Data that can be packed with zlib
    [[nodiscard]] QByteArray ReadBuffer(NByteParser& parser) const
    {
        const quint32 size = parser.ReadLe32();
        QByteArray buffer;
        if(size == 0)
        {
            return buffer;
        }
        parser.Skip(sizeof(quint32)); // the checksum
        const bool isPacked = parser.ReadU8() != 0;
        if(isPacked)
        {
            parser.Skip(sizeof(quint32)); // the code of the chunk
            const quint64 packedSize = ReadSize(parser);
            const NSourcePtr source = NGamePack::OpenZlib(std::make_unique<NMemorySource>(parser.ReadBytes(packedSize)));
            buffer = NGamePack::ReadAll(*source, size);
        }
        else
        {
            buffer = parser.ReadBytes(size);
        }
        return buffer;
    }

    // Points without a color get white if others have one.
    void ReadColors(NByteParser& parser, NModelMesh& mesh) const
    {
        constexpr float MAX_COLOR = 255;
        constexpr std::array<float, 3> WHITE{ 1, 1, 1 };
        const QByteArray buffer = ReadBuffer(parser);
        const size_t before = mesh.colors.size();
        if(buffer.isEmpty() && before == 0)
        {
            return;
        }
        const size_t count = static_cast<size_t>(buffer.size()) / sizeof(quint32);
        const size_t first = mesh.points.size() - std::min(mesh.points.size(), count);
        mesh.colors.resize(mesh.points.size(), WHITE);
        for(size_t place = 0; first + place < mesh.colors.size(); place++)
        {
            for(size_t part = 0; part < WHITE.size(); part++)
            {
                mesh.colors[first + place][part] = static_cast<quint8>(buffer[static_cast<qsizetype>(place * sizeof(quint32) + part)]) / MAX_COLOR;
            }
        }
    }

    [[nodiscard]] static QString ReadText(NByteParser& parser)
    {
        const quint32 size = parser.ReadLe32();
        NGamePack::CheckCount(size, sizeof(quint16), parser.GetLeft());
        QString text;
        for(quint32 index = 0; index < size; index++)
        {
            const char16_t letter = parser.ReadLe16();
            text += letter == 0 ? QString() : QString(QChar(letter));
        }
        return text;
    }

    [[nodiscard]] static QString GetFileName(const QString& path)
    {
        const QString name = QString(path).replace(QLatin1Char('\\'), QLatin1Char('/')).section(QLatin1Char('/'), -1);
        return name;
    }

    template <size_t SIZE>
    void ReadVectors(NByteParser& parser, std::vector<std::array<float, SIZE>>& all) const
    {
        const QByteArray buffer = ReadBuffer(parser);
        NByteParser numbers(buffer);
        while(numbers.GetLeft() >= sizeof(float) * SIZE)
        {
            std::array<float, SIZE> value{};
            for(float& part : value)
            {
                part = ReadFloat(numbers);
            }
            all.push_back(value);
        }
    }

    QByteArray data;
    bool hasLongSizes = false;
};

}

QStringList NRhinoFormat::GetSuffixes() const
{
    return { QStringLiteral("3dm") };
}

bool NRhinoFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = file.Peek(0, MAGIC.size()) == MAGIC;
    return isMatch;
}

NArchiveReaderPtr NRhinoFormat::Open(const NFileReaderPtr& file) const
{
    const auto rhino = std::make_shared<const NRhinoFile>(file);
    auto reader = std::make_unique<NPackedReader>();
    NModelFiles files(*reader);
    std::vector<int> materials;
    for(const NChunk& table : rhino->ReadAll())
    {
        if(table.code != PROPERTY_TABLE && table.code != OBJECT_TABLE && table.code != MATERIAL_TABLE)
        {
            continue;
        }
        for(const NChunk& chunk : rhino->ReadChunks(table.data))
        {
            if(chunk.code == PREVIEW)
            {
                files.AddText(QStringLiteral("thumbnail.bmp"), rhino->ReadPicture(chunk.data));
            }
            else if(chunk.code == MATERIAL)
            {
                NModelMaterial material;
                try
                {
                    material = rhino->ReadMaterial(chunk.data);
                }
                catch(const NArchiveError& error)
                {
                    files.KeepError(error); // the shapes are still good
                }
                materials.push_back(files.AddMaterial(std::move(material)));
            }
            else if(chunk.code == OBJECT)
            {
                const std::vector<quint64> starts = rhino->FindObjects(chunk.data, MESH_CLASS);
                const std::vector<NChunk> parts = rhino->ReadChunks(chunk.data);
                const auto found = std::ranges::find(parts, ATTRIBUTES, &NChunk::code);
                const NRhinoFile::NAttributes attributes = found == parts.end() ? NRhinoFile::NAttributes() : rhino->ReadAttributes(found->data);
                if(!starts.empty())
                {
                    files.AddMesh(attributes.name, [rhino, starts, material = attributes.material]
                                  {
                                      auto mesh = std::make_shared<NModelMesh>();
                                      for(const quint64 start : starts)
                                      {
                                          rhino->ReadMesh(start, *mesh, material);
                                      }
                                      return mesh;
                                  },
                                  {}, materials);
                }
            }
        }
    }
    files.Finish();
    return reader;
}

}
