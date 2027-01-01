#include "NBlitzFormat.h"

#include "NByteParser.h"
#include "NDocumentFiles.h"
#include "NModelFiles.h"
#include "NNameDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 HEADER_SIZE = 8; // of a chunk

[[nodiscard]] float ReadFloat(NByteParser& parser)
{
    return std::bit_cast<float>(parser.ReadLe32());
}

class NBlitzReader final
{
public:
    explicit NBlitzReader(const NFileReaderPtr& file)
        : data(NDocumentFiles::Read(*file))
    {
    }

    [[nodiscard]] NArchiveReaderPtr Read()
    {
        ForEachChunk(this->data, [this](const QByteArray& name, const QByteArray& content)
                     {
                         if(name == "BB3D")
                         {
                             ForEachChunk(content.mid(sizeof(quint32)), [this](const QByteArray& part, const QByteArray& inner) // behind the version
                                          {
                                              ReadPart(part, inner);
                                          });
                         }
                     });
        this->files.Finish();
        return std::move(this->reader);
    }

private:
    static void ForEachChunk(const QByteArray& content, const std::function<void(const QByteArray& name, const QByteArray& data)>& onChunk)
    {
        NByteParser parser(content);
        while(parser.GetLeft() >= HEADER_SIZE)
        {
            const QByteArray name = parser.ReadBytes(sizeof(quint32));
            const quint64 size = parser.ReadLe32();
            onChunk(name, parser.ReadBytes(std::min(size, parser.GetLeft())));
        }
    }

    void ReadPart(const QByteArray& name, const QByteArray& content)
    {
        if(name == "TEXS")
        {
            NByteParser parser(content);
            while(parser.GetLeft() > 0)
            {
                constexpr quint64 PLACE_SIZE = 7 * sizeof(quint32); // flags, blending, position, scale, and angle
                this->textures.push_back(NNameDecoder::Decode(parser.ReadCString()));
                parser.Skip(PLACE_SIZE);
            }
        }
        else if(name == "BRUS")
        {
            ReadMaterials(content);
        }
        else if(name == "NODE")
        {
            ReadNode(content, NModelPlace(), 0);
        }
    }

    void ReadMaterials(const QByteArray& content)
    {
        constexpr quint32 MAX_TEXTURES = 8;
        NByteParser parser(content);
        const quint32 textureCount = parser.ReadLe32();
        if(textureCount > MAX_TEXTURES)
        {
            ThrowDamaged();
        }
        while(parser.GetLeft() > 0)
        {
            NModelMaterial material;
            material.name = NNameDecoder::Decode(parser.ReadCString());
            material.color = { ReadFloat(parser), ReadFloat(parser), ReadFloat(parser) };
            material.alpha = ReadFloat(parser);
            parser.Skip(sizeof(quint32) * 3); // shininess, blending, and effects
            for(quint32 index = 0; index < textureCount; index++)
            {
                const quint32 texture = parser.ReadLe32();
                if(index == 0 && texture < this->textures.size())
                {
                    material.texture = this->textures[texture];
                }
            }
            this->files.AddMaterial(std::move(material));
        }
    }

    void ReadNode(const QByteArray& content, const NModelPlace& parent, int depth)
    {
        constexpr int MAX_DEPTH = 200;
        if(depth > MAX_DEPTH)
        {
            ThrowDamaged();
        }
        NByteParser parser(content);
        const QString name = NNameDecoder::Decode(parser.ReadCString());
        const std::array<float, 3> move{ ReadFloat(parser), ReadFloat(parser), ReadFloat(parser) };
        const std::array<float, 3> scale{ ReadFloat(parser), ReadFloat(parser), ReadFloat(parser) };
        const std::array<float, 4> turn{ ReadFloat(parser), ReadFloat(parser), ReadFloat(parser), ReadFloat(parser) };
        // Blitz3D counts angles the other way around.
        const NModelPlace place = parent * NModelPlace::Move(move[0], move[1], move[2]) * NModelPlace::Turn(-turn[1], -turn[2], -turn[3], turn[0]) * NModelPlace::Scale(scale[0], scale[1], scale[2]);
        ForEachChunk(parser.ReadBytes(parser.GetLeft()), [this, &name, &place, depth](const QByteArray& part, const QByteArray& inner)
                     {
                         if(part == "MESH")
                         {
                             this->files.AddMesh(name, ReadMesh(inner), place);
                         }
                         else if(part == "NODE")
                         {
                             ReadNode(inner, place, depth + 1);
                         }
                     });
    }

    [[nodiscard]] static NModelMesh ReadMesh(const QByteArray& content)
    {
        NModelMesh mesh;
        NByteParser start(content);
        const int common = static_cast<int>(start.ReadLe32()); // the material of the whole mesh, or -1
        ForEachChunk(content.mid(sizeof(quint32)), [&mesh, common](const QByteArray& name, const QByteArray& data)
                     {
                         NByteParser parser(data);
                         if(name == "VRTS")
                         {
                             ReadPoints(mesh, parser);
                         }
                         else if(name == "TRIS")
                         {
                             const int own = static_cast<int>(parser.ReadLe32());
                             while(parser.GetLeft() >= sizeof(quint32) * 3)
                             {
                                 for(int corner = 0; corner < 3; corner++)
                                 {
                                     const quint32 point = parser.ReadLe32();
                                     mesh.corners.push_back({ point, point, point });
                                 }
                                 mesh.EndFace(own < 0 ? common : own);
                             }
                         }
                     });
        return mesh;
    }

    static void ReadPoints(NModelMesh& mesh, NByteParser& parser)
    {
        constexpr quint32 HAS_NORMAL = 1;
        constexpr quint32 HAS_COLOR = 2;
        constexpr quint32 MAX_PARTS = 16;
        const quint32 flags = parser.ReadLe32();
        const quint32 setCount = parser.ReadLe32();
        const quint32 setSize = parser.ReadLe32();
        if(setCount > MAX_PARTS || setSize > MAX_PARTS)
        {
            ThrowDamaged();
        }
        while(parser.GetLeft() > 0)
        {
            mesh.points.push_back({ ReadFloat(parser), ReadFloat(parser), ReadFloat(parser) });
            if((flags & HAS_NORMAL) != 0)
            {
                mesh.normals.push_back({ ReadFloat(parser), ReadFloat(parser), ReadFloat(parser) });
            }
            if((flags & HAS_COLOR) != 0)
            {
                mesh.colors.push_back({ ReadFloat(parser), ReadFloat(parser), ReadFloat(parser) });
                parser.Skip(sizeof(float)); // alpha
            }
            if(setCount > 0 && setSize >= 2)
            {
                const float across = ReadFloat(parser);
                mesh.coords.push_back({ across, 1 - ReadFloat(parser) });
                parser.Skip((quint64{ setCount } * setSize - 2) * sizeof(float));
            }
            else
            {
                parser.Skip(quint64{ setCount } * setSize * sizeof(float));
            }
        }
    }

    QByteArray data;
    std::unique_ptr<NPackedReader> reader = std::make_unique<NPackedReader>();
    NModelFiles files{ *this->reader };
    QStringList textures;
};

}

QStringList NBlitzFormat::GetSuffixes() const
{
    return { QStringLiteral("b3d") };
}

bool NBlitzFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = file.Peek(0, sizeof(quint32)) == "BB3D";
    return isMatch;
}

NArchiveReaderPtr NBlitzFormat::Open(const NFileReaderPtr& file) const
{
    NArchiveReaderPtr reader = NBlitzReader(file).Read();
    return reader;
}

}
