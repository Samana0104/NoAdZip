#include "NRhinoFormat.h"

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
constexpr quint32 PREVIEW = 0x20008025;
constexpr quint32 CLASS_DATA = 0x0002FFFC;
// How meshes are marked, wherever they are in an object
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

    // Where the meshes in an object start. The curved surfaces have one for each side.
    [[nodiscard]] std::vector<quint64> FindMeshes(const NExtent& object) const
    {
        constexpr quint64 CHECKSUM_SIZE = 4;
        std::vector<quint64> starts;
        const QByteArrayView view = QByteArrayView(this->data).sliced(static_cast<qsizetype>(object.offset), static_cast<qsizetype>(object.size));
        for(qsizetype place = view.indexOf(MESH_CLASS); place >= 0; place = view.indexOf(MESH_CLASS, place + 1))
        {
            const quint64 start = object.offset + static_cast<quint64>(place + MESH_CLASS.size()) + CHECKSUM_SIZE;
            NByteParser parser = Open(start);
            if(parser.GetLeft() > sizeof(quint32) + sizeof(quint64) && parser.ReadLe32() == CLASS_DATA)
            {
                static_cast<void>(ReadSize(parser));
                starts.push_back(parser.GetPos());
            }
        }
        return starts;
    }

    void ReadMesh(quint64 start, NModelMesh& mesh) const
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
            mesh.EndFace();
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
    for(const NChunk& table : rhino->ReadAll())
    {
        if(table.code != PROPERTY_TABLE && table.code != OBJECT_TABLE)
        {
            continue;
        }
        for(const NChunk& chunk : rhino->ReadChunks(table.data))
        {
            if(chunk.code == PREVIEW)
            {
                files.AddText(QStringLiteral("thumbnail.bmp"), rhino->ReadPicture(chunk.data));
            }
            else if(chunk.code == OBJECT)
            {
                const std::vector<quint64> starts = rhino->FindMeshes(chunk.data);
                if(!starts.empty())
                {
                    files.AddMesh({}, [rhino, starts]
                                  {
                                      auto mesh = std::make_shared<NModelMesh>();
                                      for(const quint64 start : starts)
                                      {
                                          rhino->ReadMesh(start, *mesh);
                                      }
                                      return mesh;
                                  });
                }
            }
        }
    }
    files.Finish();
    return reader;
}

}
