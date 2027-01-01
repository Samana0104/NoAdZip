#include "N3dStudioFormat.h"

#include "NByteParser.h"
#include "NGamePack.h"
#include "NModelFiles.h"
#include "NNameDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 HEAD_SIZE = 6;

enum class NChunkKind : quint16
{
    VERSION = 0x0002,
    COLOR = 0x0010,
    BYTE_COLOR = 0x0011,
    BYTE_COLOR_LINEAR = 0x0012,
    COLOR_LINEAR = 0x0013,
    PERCENT = 0x0030,
    PERCENT_FLOAT = 0x0031,
    SCENE = 0x3D3D,
    OBJECT = 0x4000,
    MESH = 0x4100,
    POINTS = 0x4110,
    FACES = 0x4120,
    FACE_MATERIAL = 0x4130,
    COORDS = 0x4140,
    MAIN = 0x4D4D,
    TEXTURE_PATH = 0xA300,
    MATERIAL_NAME = 0xA000,
    MATERIAL_COLOR = 0xA020,
    MATERIAL_CLEAR = 0xA050,
    MATERIAL_TEXTURE = 0xA200,
    MATERIAL = 0xAFFF,
    PROJECT = 0xC23D // instead of MAIN
};

struct NChunk
{
    NChunkKind kind = NChunkKind::MAIN;
    NExtent data;
};

// The file is a tree of chunks. The last one can be cut off.
[[nodiscard]] std::vector<NChunk> ReadChunks(const NFileReader& file, const NExtent& parent)
{
    std::vector<NChunk> chunks;
    quint64 pos = parent.offset;
    const quint64 end = parent.offset + parent.size;
    while(end - pos >= HEAD_SIZE)
    {
        NByteParser parser(file.ReadBlock(pos, HEAD_SIZE));
        const NChunkKind kind = static_cast<NChunkKind>(parser.ReadLe16());
        const quint64 size = std::min<quint64>(parser.ReadLe32(), end - pos);
        if(size < HEAD_SIZE)
        {
            break;
        }
        chunks.push_back({ kind, { pos + HEAD_SIZE, size - HEAD_SIZE } });
        pos += size;
    }
    return chunks;
}

[[nodiscard]] const NChunk* Find(const std::vector<NChunk>& chunks, NChunkKind kind)
{
    const auto found = std::ranges::find(chunks, kind, &NChunk::kind);
    return found == chunks.end() ? nullptr : &*found;
}

// Reads a name, and returns the size with the zero byte behind it.
[[nodiscard]] QByteArray ReadName(const NFileReader& file, const NExtent& data)
{
    constexpr quint64 MAX_SIZE = 1024;
    const QByteArray bytes = file.ReadBlock(data.offset, std::min(data.size, MAX_SIZE));
    const qsizetype end = bytes.indexOf('\0');
    return end < 0 ? bytes : bytes.left(end);
}

[[nodiscard]] float ReadFloat(NByteParser& parser)
{
    return std::bit_cast<float>(parser.ReadLe32());
}

[[nodiscard]] NModelMeshPtr LoadMesh(const NFileReader& file, const NExtent& data, const QHash<QByteArray, int>& materials)
{
    auto mesh = std::make_shared<NModelMesh>();
    const std::vector<NChunk> chunks = ReadChunks(file, data);
    const NChunk* const points = Find(chunks, NChunkKind::POINTS);
    if(points != nullptr)
    {
        NByteParser parser(file.ReadBlock(points->data.offset, points->data.size));
        mesh->points.resize(parser.ReadLe16());
        for(std::array<float, 3>& point : mesh->points)
        {
            point = { ReadFloat(parser), ReadFloat(parser), ReadFloat(parser) };
        }
    }
    const NChunk* const coords = Find(chunks, NChunkKind::COORDS);
    if(coords != nullptr)
    {
        NByteParser parser(file.ReadBlock(coords->data.offset, coords->data.size));
        mesh->coords.resize(parser.ReadLe16());
        for(std::array<float, 2>& coord : mesh->coords)
        {
            coord = { ReadFloat(parser), ReadFloat(parser) };
        }
    }
    const NChunk* const faces = Find(chunks, NChunkKind::FACES);
    if(faces == nullptr)
    {
        return mesh;
    }
    constexpr quint64 FACE_SIZE = 8;
    NByteParser parser(file.ReadBlock(faces->data.offset, faces->data.size));
    const quint16 count = parser.ReadLe16();
    const bool hasCoords = !mesh->coords.empty();
    for(quint16 face = 0; face < count; face++)
    {
        for(int corner = 0; corner < 3; corner++)
        {
            const quint32 point = parser.ReadLe16();
            mesh->corners.push_back({ point, hasCoords ? point : NModelMesh::NONE });
        }
        parser.Skip(sizeof(quint16)); // which edges to show
        mesh->EndFace();
    }
    const quint64 listSize = sizeof(count) + count * FACE_SIZE;
    for(const NChunk& chunk : ReadChunks(file, { faces->data.offset + listSize, faces->data.size - listSize }))
    {
        if(chunk.kind == NChunkKind::FACE_MATERIAL)
        {
            const QByteArray name = ReadName(file, chunk.data);
            NByteParser list(file.ReadBlock(chunk.data.offset, chunk.data.size));
            list.Skip(static_cast<quint64>(name.size()) + 1);
            const quint16 used = list.ReadLe16();
            for(quint16 index = 0; index < used; index++)
            {
                const quint16 face = list.ReadLe16();
                if(face < mesh->faces.size())
                {
                    mesh->faces[face].material = materials.value(name, -1);
                }
            }
        }
    }
    return mesh;
}

[[nodiscard]] NModelMaterial ReadMaterial(const NFileReader& file, const std::vector<NChunk>& chunks)
{
    NModelMaterial material;
    for(const NChunk& chunk : chunks)
    {
        for(const NChunk& value : chunk.kind == NChunkKind::MATERIAL_NAME ? std::vector<NChunk>() : ReadChunks(file, chunk.data))
        {
            NByteParser parser(file.ReadBlock(value.data.offset, std::min<quint64>(value.data.size, 1024)));
            if(chunk.kind == NChunkKind::MATERIAL_COLOR && (value.kind == NChunkKind::COLOR || value.kind == NChunkKind::COLOR_LINEAR))
            {
                material.color = { ReadFloat(parser), ReadFloat(parser), ReadFloat(parser) };
            }
            else if(chunk.kind == NChunkKind::MATERIAL_COLOR && (value.kind == NChunkKind::BYTE_COLOR || value.kind == NChunkKind::BYTE_COLOR_LINEAR))
            {
                constexpr double WHITE = 255;
                material.color = { parser.ReadU8() / WHITE, parser.ReadU8() / WHITE, parser.ReadU8() / WHITE };
            }
            else if(chunk.kind == NChunkKind::MATERIAL_CLEAR && value.kind == NChunkKind::PERCENT)
            {
                constexpr double ALL = 100;
                material.alpha = 1 - parser.ReadLe16() / ALL;
            }
            else if(chunk.kind == NChunkKind::MATERIAL_CLEAR && value.kind == NChunkKind::PERCENT_FLOAT)
            {
                material.alpha = 1 - ReadFloat(parser);
            }
            else if(chunk.kind == NChunkKind::MATERIAL_TEXTURE && value.kind == NChunkKind::TEXTURE_PATH)
            {
                material.texture = NNameDecoder::Decode(ReadName(file, value.data));
            }
        }
    }
    return material;
}

}

QStringList N3dStudioFormat::GetSuffixes() const
{
    return { QStringLiteral("3ds"), QStringLiteral("prj") };
}

bool N3dStudioFormat::IsMatch(const NFileReader& file) const
{
    const QByteArray head = file.Peek(0, HEAD_SIZE * 2);
    bool isMatch = false;
    if(head.size() == static_cast<qsizetype>(HEAD_SIZE * 2) && (head.startsWith("MM") || head.startsWith("\x3D\xC2")))
    {
        NByteParser parser(head);
        parser.Skip(sizeof(quint16));
        const quint32 size = parser.ReadLe32();
        const NChunkKind first = static_cast<NChunkKind>(parser.ReadLe16());
        const quint32 firstSize = parser.ReadLe32();
        isMatch = size > HEAD_SIZE && firstSize >= HEAD_SIZE && firstSize <= size && (first == NChunkKind::VERSION || first == NChunkKind::SCENE);
    }
    return isMatch;
}

NArchiveReaderPtr N3dStudioFormat::Open(const NFileReaderPtr& file) const
{
    auto reader = std::make_unique<NPackedReader>();
    NModelFiles files(*reader);
    const std::vector<NChunk> root = ReadChunks(*file, { 0, file->GetSize() });
    const std::vector<NChunk> main = root.empty() ? std::vector<NChunk>() : ReadChunks(*file, root.front().data);
    const NChunk* const scene = Find(main, NChunkKind::SCENE);
    if(scene == nullptr)
    {
        ThrowDamaged();
    }
    const std::vector<NChunk> parts = ReadChunks(*file, scene->data);
    auto materials = std::make_shared<QHash<QByteArray, int>>();
    for(const NChunk& part : parts)
    {
        if(part.kind == NChunkKind::MATERIAL)
        {
            const std::vector<NChunk> chunks = ReadChunks(*file, part.data);
            const NChunk* const nameChunk = Find(chunks, NChunkKind::MATERIAL_NAME);
            const QByteArray name = nameChunk == nullptr ? QByteArray() : ReadName(*file, nameChunk->data);
            NModelMaterial material = ReadMaterial(*file, chunks);
            material.name = NNameDecoder::Decode(name);
            materials->insert(name, files.AddMaterial(std::move(material)));
        }
    }
    for(const NChunk& part : parts)
    {
        if(part.kind != NChunkKind::OBJECT)
        {
            continue;
        }
        const QByteArray name = ReadName(*file, part.data);
        const quint64 nameSize = std::min(static_cast<quint64>(name.size()) + 1, part.data.size);
        for(const NChunk& chunk : ReadChunks(*file, { part.data.offset + nameSize, part.data.size - nameSize }))
        {
            if(chunk.kind == NChunkKind::MESH)
            {
                files.AddMesh(NNameDecoder::Decode(name), [file, data = chunk.data, materials]
                              {
                                  NModelMeshPtr mesh = LoadMesh(*file, data, *materials);
                                  return mesh;
                              });
            }
        }
    }
    files.Finish();
    return reader;
}

}
