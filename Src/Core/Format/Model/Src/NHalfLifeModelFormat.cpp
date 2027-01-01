#include "NHalfLifeModelFormat.h"

#include <QFileInfo>

#include "NByteParser.h"
#include "NDocumentFiles.h"
#include "NGamePack.h"
#include "NModelFiles.h"
#include "NNameDecoder.h"
#include "NPngImage.h"

namespace NoAdZip
{

namespace
{

constexpr QByteArrayView MAGIC("IDST\x0A\0\0\0", 8);
constexpr quint64 NAME_SIZE = 64;
constexpr quint64 BONE_NAME_SIZE = 32;
constexpr quint64 COUNTS_PLACE = 140; // of the lists in the header
constexpr quint32 MAX_COUNT = 100'000;

// A list in the file: how many, and where
struct NList
{
    quint32 count = 0;
    quint32 start = 0;
};

[[nodiscard]] float ReadFloat(NByteParser& parser)
{
    return std::bit_cast<float>(parser.ReadLe32());
}

[[nodiscard]] NList ReadList(NByteParser& parser)
{
    NList list;
    list.count = parser.ReadLe32();
    list.start = parser.ReadLe32();
    if(list.count > MAX_COUNT)
    {
        ThrowDamaged();
    }
    return list;
}

struct NHeader
{
    NList bones;
    NList textures;
    NList skins; // the count is the number of textures in one skin
    NList bodyParts;
};

[[nodiscard]] NHeader ReadHeader(NByteParser& parser)
{
    parser.Seek(COUNTS_PLACE);
    NHeader header;
    header.bones = ReadList(parser);
    parser.Skip(sizeof(quint32) * 8); // controllers, hit boxes, movements, and their groups
    header.textures = ReadList(parser);
    parser.Skip(sizeof(quint32)); // where the pixels are
    header.skins.count = parser.ReadLe32();
    parser.Skip(sizeof(quint32)); // number of skins
    header.skins.start = parser.ReadLe32();
    header.bodyParts = ReadList(parser);
    if(header.skins.count > MAX_COUNT)
    {
        ThrowDamaged();
    }
    return header;
}

struct NTextureSize
{
    quint32 width = 1;
    quint32 height = 1;
};

class NHalfLifeReader final
{
public:
    explicit NHalfLifeReader(const NFileReaderPtr& file)
        : file(file)
        , parser(NDocumentFiles::Read(*file))
    {
    }

    [[nodiscard]] NArchiveReaderPtr Read()
    {
        const NHeader header = ReadHeader(this->parser);
        ReadTextures(header);
        ReadBones(header.bones);
        ReadBodyParts(header.bodyParts);
        this->files.Finish();
        return std::move(this->reader);
    }

private:
    // The textures can be in a second file: "name.mdl" and "nameT.mdl"
    void ReadTextures(const NHeader& header)
    {
        if(header.textures.count > 0 || header.bodyParts.count == 0)
        {
            AddTextures(this->parser, header);
            return;
        }
        const QFileInfo info(this->file->GetPath());
        const QString path = NGamePack::GetNeighbor(*this->file, info.completeBaseName() + QStringLiteral("t.mdl"));
        const QString upperPath = NGamePack::GetNeighbor(*this->file, info.completeBaseName() + QStringLiteral("T.mdl"));
        const QString found = QFileInfo::exists(path) ? path : upperPath;
        if(QFileInfo::exists(found))
        {
            const NFileReader neighbor(found);
            if(neighbor.Peek(0, MAGIC.size()) == MAGIC)
            {
                NByteParser other(NDocumentFiles::Read(neighbor));
                const NHeader otherHeader = ReadHeader(other);
                AddTextures(other, otherHeader);
            }
        }
    }

    void AddTextures(NByteParser& source, const NHeader& header)
    {
        constexpr quint64 COLOR_COUNT = 256;
        constexpr quint64 COLOR_SIZE = 3;
        constexpr quint32 HAS_HOLES = 0x40;
        constexpr quint32 MAX_SIDE = 16384;
        for(quint32 number = 0; number < header.textures.count; number++)
        {
            source.Seek(header.textures.start + number * (NAME_SIZE + sizeof(quint32) * 4));
            const QString name = NNameDecoder::Decode(NGamePack::ReadName(source, NAME_SIZE));
            const quint32 flags = source.ReadLe32();
            const NTextureSize size{ source.ReadLe32(), source.ReadLe32() };
            source.Seek(source.ReadLe32());
            if(size.width == 0 || size.height == 0 || size.width > MAX_SIDE || size.height > MAX_SIDE)
            {
                ThrowDamaged();
            }
            const QByteArray indices = source.ReadBytes(quint64{ size.width } * size.height);
            const QByteArray palette = source.ReadBytes(COLOR_COUNT * COLOR_SIZE);
            std::vector<quint8> pixels;
            pixels.reserve(static_cast<size_t>(indices.size()) * NPngImage::PIXEL_SIZE);
            for(const char letter : indices)
            {
                const quint8 index = static_cast<quint8>(letter);
                const char* const color = palette.constData() + index * COLOR_SIZE;
                pixels.insert(pixels.end(), color, color + COLOR_SIZE);
                const bool isHole = (flags & HAS_HOLES) != 0 && index == COLOR_COUNT - 1;
                pixels.push_back(isHole ? 0 : std::numeric_limits<quint8>::max());
            }
            NModelMaterial material;
            material.name = name.section(QLatin1Char('.'), 0, 0);
            material.color = { 1, 1, 1 };
            material.texture = this->files.AddTexture(material.name + QStringLiteral(".png"), this->file, NPngImage::Make(size.width, size.height, pixels));
            this->files.AddMaterial(std::move(material));
            this->sizes.push_back(size);
        }
        NGamePack::CheckCount(header.skins.count, sizeof(quint16), this->file->GetSize());
        source.Seek(header.skins.start);
        for(quint32 number = 0; number < header.skins.count; number++)
        {
            this->skins.push_back(source.ReadLe16());
        }
    }

    void ReadBones(const NList& bones)
    {
        this->parser.Seek(bones.start);
        for(quint32 number = 0; number < bones.count; number++)
        {
            this->parser.Skip(BONE_NAME_SIZE);
            const quint32 parent = this->parser.ReadLe32();
            this->parser.Skip(sizeof(quint32) * 7); // flags and controllers
            const std::array<double, 3> move{ ReadFloat(this->parser), ReadFloat(this->parser), ReadFloat(this->parser) };
            const std::array<double, 3> turn{ ReadFloat(this->parser), ReadFloat(this->parser), ReadFloat(this->parser) };
            this->parser.Skip(sizeof(float) * 6); // scales for the movements
            NModelPlace place = NModelPlace::Move(move[0], move[1], move[2]);
            for(int axis = 2; axis >= 0; axis--)
            {
                place = place * NModelPlace::TurnAxis(axis, turn[static_cast<size_t>(axis)] * 180 / std::numbers::pi);
            }
            this->bones.push_back(parent < number ? this->bones[parent] * place : place);
        }
    }

    void ReadBodyParts(const NList& bodyParts)
    {
        constexpr quint64 BODY_PART_SIZE = NAME_SIZE + sizeof(quint32) * 3;
        constexpr quint64 MODEL_SIZE = NAME_SIZE + sizeof(quint32) * 12;
        for(quint32 number = 0; number < bodyParts.count; number++)
        {
            this->parser.Seek(bodyParts.start + number * BODY_PART_SIZE + NAME_SIZE);
            const quint32 count = this->parser.ReadLe32();
            this->parser.Skip(sizeof(quint32));
            const quint32 start = this->parser.ReadLe32();
            NGamePack::CheckCount(count, MODEL_SIZE, this->file->GetSize());
            for(quint32 model = 0; model < count; model++)
            {
                this->parser.Seek(start + model * MODEL_SIZE);
                ReadModel();
            }
        }
    }

    // Points or normals. Each of them belongs to a bone.
    [[nodiscard]] std::vector<std::array<float, 3>> ReadVectors(quint32 count, quint32 boneStart, quint32 start, bool isDirection)
    {
        NGamePack::CheckCount(count, sizeof(float) * 3, this->file->GetSize());
        this->parser.Seek(boneStart);
        const QByteArray owners = this->parser.ReadBytes(count);
        this->parser.Seek(start);
        std::vector<std::array<float, 3>> vectors(count);
        for(quint32 number = 0; number < count; number++)
        {
            const std::array<double, 3> value{ ReadFloat(this->parser), ReadFloat(this->parser), ReadFloat(this->parser) };
            const size_t bone = static_cast<quint8>(owners[number]);
            if(bone >= this->bones.size())
            {
                ThrowDamaged();
            }
            const std::array<double, 3> mapped = this->bones[bone].MapPoint(value[0], value[1], value[2]);
            const std::array<double, 3> origin = isDirection ? this->bones[bone].MapPoint(0, 0, 0) : std::array<double, 3>{};
            for(size_t axis = 0; axis < mapped.size(); axis++)
            {
                vectors[number][axis] = static_cast<float>(mapped[axis] - origin[axis]);
            }
        }
        return vectors;
    }

    void ReadModel()
    {
        constexpr quint64 MESH_SIZE = sizeof(quint32) * 5;
        const QString name = NNameDecoder::Decode(NGamePack::ReadName(this->parser, NAME_SIZE));
        this->parser.Skip(sizeof(quint32) * 2); // kind and radius
        const NList meshes = ReadList(this->parser);
        const quint32 pointCount = this->parser.ReadLe32();
        const quint32 pointBones = this->parser.ReadLe32();
        const quint32 pointStart = this->parser.ReadLe32();
        const quint32 normalCount = this->parser.ReadLe32();
        const quint32 normalBones = this->parser.ReadLe32();
        const quint32 normalStart = this->parser.ReadLe32();
        NModelMesh mesh;
        mesh.points = ReadVectors(pointCount, pointBones, pointStart, false);
        mesh.normals = ReadVectors(normalCount, normalBones, normalStart, true);
        for(quint32 number = 0; number < meshes.count; number++)
        {
            this->parser.Seek(meshes.start + number * MESH_SIZE + sizeof(quint32));
            const quint32 start = this->parser.ReadLe32();
            const quint32 skin = this->parser.ReadLe32();
            const size_t texture = skin < this->skins.size() ? this->skins[skin] : skin;
            this->parser.Seek(start);
            ReadStrips(mesh, texture);
        }
        this->files.AddMesh(name.section(QLatin1Char('.'), 0, 0), std::move(mesh));
    }

    // Rows of triangles: each corner makes one with the two before it, or with the first one and the one before it.
    void ReadStrips(NModelMesh& mesh, size_t texture)
    {
        const NTextureSize size = texture < this->sizes.size() ? this->sizes[texture] : NTextureSize{};
        while(true)
        {
            const qint16 stored = static_cast<qint16>(this->parser.ReadLe16());
            if(stored == 0)
            {
                break;
            }
            const bool isFan = stored < 0;
            const int count = std::abs(int{ stored });
            this->cornerCount += static_cast<size_t>(count);
            // Damaged files can show the same row again and again.
            if(this->cornerCount > this->file->GetSize())
            {
                ThrowDamaged();
            }
            std::vector<NModelMesh::NCorner> corners;
            for(int number = 0; number < count; number++)
            {
                NModelMesh::NCorner corner;
                corner.point = this->parser.ReadLe16();
                corner.normal = this->parser.ReadLe16();
                corner.coord = static_cast<quint32>(mesh.coords.size());
                const float across = static_cast<qint16>(this->parser.ReadLe16());
                const float down = static_cast<qint16>(this->parser.ReadLe16());
                mesh.coords.push_back({ across / static_cast<float>(size.width), 1 - down / static_cast<float>(size.height) });
                corners.push_back(corner);
            }
            for(size_t last = 2; last < corners.size(); last++)
            {
                const bool isOdd = !isFan && last % 2 != 0;
                const NModelMesh::NCorner& first = corners[isFan ? 0 : last - (isOdd ? 1 : 2)];
                const NModelMesh::NCorner& second = corners[isOdd ? last - 2 : last - 1];
                // The faces turn the other way than in other programs.
                mesh.corners.insert(mesh.corners.end(), { corners[last], second, first });
                mesh.EndFace(static_cast<int>(texture));
            }
        }
    }

    NFileReaderPtr file;
    NByteParser parser;
    std::unique_ptr<NPackedReader> reader = std::make_unique<NPackedReader>();
    NModelFiles files{ *this->reader };
    std::vector<NTextureSize> sizes;
    std::vector<size_t> skins;
    std::vector<NModelPlace> bones;
    size_t cornerCount = 0;
};

}

QStringList NHalfLifeModelFormat::GetSuffixes() const
{
    return { QStringLiteral("mdl") };
}

bool NHalfLifeModelFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = file.Peek(0, MAGIC.size()) == MAGIC;
    return isMatch;
}

NArchiveReaderPtr NHalfLifeModelFormat::Open(const NFileReaderPtr& file) const
{
    NArchiveReaderPtr reader = NHalfLifeReader(file).Read();
    return reader;
}

}
