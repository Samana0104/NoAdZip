#include "NMikuFormat.h"

#include "NByteParser.h"
#include "NDocumentFiles.h"
#include "NGamePack.h"
#include "NModelFiles.h"
#include "NNameDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr QByteArrayView MAGIC("PMX ");
constexpr QByteArrayView OLD_MAGIC("Pmd\0\0\x80\x3F", 7); // version 1.0

[[nodiscard]] float ReadFloat(NByteParser& parser)
{
    return std::bit_cast<float>(parser.ReadLe32());
}

[[nodiscard]] QString GetFileName(QString path)
{
    const QString name = path.replace(QLatin1Char('\\'), QLatin1Char('/')).section(QLatin1Char('/'), -1);
    return name;
}

class NMikuReader final
{
public:
    explicit NMikuReader(const NFileReaderPtr& file)
        : parser(NDocumentFiles::Read(*file))
        , isOld(file->Peek(0, MAGIC.size()) != MAGIC)
    {
    }

    [[nodiscard]] NArchiveReaderPtr Read()
    {
        if(this->isOld)
        {
            ReadOld();
        }
        else
        {
            ReadNew();
        }
        // These programs count the depth in the other direction.
        this->files.AddMesh({}, std::move(this->mesh), NModelPlace::Scale(1, 1, -1));
        this->files.Finish();
        return std::move(this->reader);
    }

private:
    [[nodiscard]] QString ReadText()
    {
        const quint32 size = this->parser.ReadLe32();
        const QByteArray bytes = this->parser.ReadBytes(size);
        const QString text = this->isUtf8 ? QString::fromUtf8(bytes) : NNameDecoder::DecodeUtf16(bytes);
        return text;
    }

    [[nodiscard]] quint32 ReadIndex(quint8 size)
    {
        quint32 index = 0;
        if(size == sizeof(quint8))
        {
            index = this->parser.ReadU8();
        }
        else if(size == sizeof(quint16))
        {
            index = this->parser.ReadLe16();
        }
        else
        {
            index = this->parser.ReadLe32();
        }
        return index;
    }

    // Place, direction, and place in the texture
    void ReadPoint()
    {
        this->mesh.points.push_back({ ReadFloat(this->parser), ReadFloat(this->parser), ReadFloat(this->parser) });
        this->mesh.normals.push_back({ ReadFloat(this->parser), ReadFloat(this->parser), ReadFloat(this->parser) });
        const float across = ReadFloat(this->parser);
        this->mesh.coords.push_back({ across, 1 - ReadFloat(this->parser) });
    }

    void AddFaces(quint32 cornerCount, int material)
    {
        constexpr quint32 CORNERS = 3;
        for(quint32 number = 0; number + CORNERS <= cornerCount && this->nextIndex + CORNERS <= this->indices.size(); number += CORNERS)
        {
            for(quint32 corner = 0; corner < CORNERS; corner++)
            {
                const quint32 point = this->indices[this->nextIndex];
                this->nextIndex++;
                this->mesh.corners.push_back({ point, point, point });
            }
            this->mesh.EndFace(material);
        }
    }

    void ReadNew()
    {
        enum class NWeightKind
        {
            ONE_BONE,
            TWO_BONES,
            FOUR_BONES,
            SPHERE,
            FOUR_TURNS
        };
        constexpr quint8 SETTING_COUNT = 8;
        this->parser.Skip(MAGIC.size() + sizeof(float)); // the version
        const quint8 count = this->parser.ReadU8();
        const QByteArray settings = this->parser.ReadBytes(count);
        if(settings.size() < SETTING_COUNT)
        {
            ThrowDamaged();
        }
        this->isUtf8 = settings[0] == 1;
        const quint8 extraCoords = static_cast<quint8>(settings[1]);
        const quint8 pointSize = static_cast<quint8>(settings[2]);
        const quint8 textureSize = static_cast<quint8>(settings[3]);
        const quint8 boneSize = static_cast<quint8>(settings[5]);

        const QString name = ReadText();
        const QString otherName = ReadText();
        const QString comment = ReadText();
        const QString otherComment = ReadText();
        // It often says who made the model and how it may be used.
        const QStringList texts{ name, otherName, comment, otherComment };
        NDocumentFiles::AddText(*this->reader, this->files.MakePath(QStringLiteral("comment.txt")), texts.join(QStringLiteral("\n\n")));

        constexpr quint64 POINT_SIZE = sizeof(float) * 8;
        const quint32 pointCount = this->parser.ReadLe32();
        NGamePack::CheckCount(pointCount, POINT_SIZE, this->parser.GetLeft());
        for(quint32 point = 0; point < pointCount; point++)
        {
            ReadPoint();
            this->parser.Skip(extraCoords * sizeof(float) * 4);
            switch(static_cast<NWeightKind>(this->parser.ReadU8()))
            {
            case NWeightKind::ONE_BONE:
                this->parser.Skip(boneSize);
                break;
            case NWeightKind::TWO_BONES:
                this->parser.Skip(boneSize * 2 + sizeof(float));
                break;
            case NWeightKind::FOUR_BONES:
            case NWeightKind::FOUR_TURNS:
                this->parser.Skip((boneSize + sizeof(float)) * 4);
                break;
            case NWeightKind::SPHERE:
                this->parser.Skip(boneSize * 2 + sizeof(float) * 10);
                break;
            default:
                ThrowDamaged();
            }
            this->parser.Skip(sizeof(float)); // the outline
        }
        const quint32 indexCount = this->parser.ReadLe32();
        NGamePack::CheckCount(indexCount, std::max<quint64>(pointSize, 1), this->parser.GetLeft());
        for(quint32 index = 0; index < indexCount; index++)
        {
            this->indices.push_back(ReadIndex(pointSize));
        }
        const quint32 textureCount = this->parser.ReadLe32();
        NGamePack::CheckCount(textureCount, sizeof(quint32), this->parser.GetLeft());
        QStringList textures;
        for(quint32 texture = 0; texture < textureCount; texture++)
        {
            textures.push_back(GetFileName(ReadText()));
        }
        const quint32 materialCount = this->parser.ReadLe32();
        NGamePack::CheckCount(materialCount, sizeof(quint32), this->parser.GetLeft());
        for(quint32 number = 0; number < materialCount; number++)
        {
            NModelMaterial material;
            material.name = ReadText();
            const QString other = ReadText();
            material.name = material.name.isEmpty() ? other : material.name;
            material.color = { ReadFloat(this->parser), ReadFloat(this->parser), ReadFloat(this->parser) };
            material.alpha = ReadFloat(this->parser);
            this->parser.Skip(sizeof(float) * 7 + 1 + sizeof(float) * 5); // highlights, ambient light, flags, and the outline
            const quint32 texture = ReadIndex(textureSize);
            material.texture = texture < static_cast<quint32>(textures.size()) ? textures[texture] : QString();
            static_cast<void>(ReadIndex(textureSize)); // reflections
            this->parser.Skip(1);
            const bool isShared = this->parser.ReadU8() != 0;
            static_cast<void>(ReadIndex(isShared ? quint8{ 1 } : textureSize)); // shades
            static_cast<void>(ReadText());
            const quint32 cornerCount = this->parser.ReadLe32();
            AddFaces(cornerCount, this->files.AddMaterial(std::move(material)));
        }
    }

    [[nodiscard]] QString ReadOldText(quint64 size)
    {
        const QString text = NNameDecoder::Decode(NGamePack::ReadName(this->parser, size), NNameDecoder::JAPANESE);
        return text;
    }

    void ReadOld()
    {
        constexpr quint64 NAME_SIZE = 20;
        constexpr quint64 COMMENT_SIZE = 256;
        constexpr quint64 POINT_SIZE = 38;
        constexpr quint64 MATERIAL_SIZE = 70;
        this->parser.Skip(OLD_MAGIC.size());
        const QString name = ReadOldText(NAME_SIZE);
        const QString comment = ReadOldText(COMMENT_SIZE);
        NDocumentFiles::AddText(*this->reader, this->files.MakePath(QStringLiteral("comment.txt")), name + QStringLiteral("\n\n") + comment);
        const quint32 pointCount = this->parser.ReadLe32();
        NGamePack::CheckCount(pointCount, POINT_SIZE, this->parser.GetLeft());
        for(quint32 point = 0; point < pointCount; point++)
        {
            ReadPoint();
            this->parser.Skip(sizeof(quint16) * 2 + 2); // bones and the outline
        }
        const quint32 indexCount = this->parser.ReadLe32();
        NGamePack::CheckCount(indexCount, sizeof(quint16), this->parser.GetLeft());
        for(quint32 index = 0; index < indexCount; index++)
        {
            this->indices.push_back(this->parser.ReadLe16());
        }
        const quint32 materialCount = this->parser.ReadLe32();
        NGamePack::CheckCount(materialCount, MATERIAL_SIZE, this->parser.GetLeft());
        for(quint32 number = 0; number < materialCount; number++)
        {
            NModelMaterial material;
            material.color = { ReadFloat(this->parser), ReadFloat(this->parser), ReadFloat(this->parser) };
            material.alpha = ReadFloat(this->parser);
            this->parser.Skip(sizeof(float) * 7 + 2); // highlights, ambient light, shades, and the outline
            const quint32 cornerCount = this->parser.ReadLe32();
            material.texture = GetFileName(ReadOldText(NAME_SIZE).section(QLatin1Char('*'), 0, 0));
            AddFaces(cornerCount, this->files.AddMaterial(std::move(material)));
        }
    }

    NByteParser parser;
    bool isOld = false;
    bool isUtf8 = false;
    std::unique_ptr<NPackedReader> reader = std::make_unique<NPackedReader>();
    NModelFiles files{ *this->reader };
    NModelMesh mesh;
    std::vector<quint32> indices;
    size_t nextIndex = 0;
};

}

QStringList NMikuFormat::GetSuffixes() const
{
    return { QStringLiteral("pmx"), QStringLiteral("pmd") };
}

bool NMikuFormat::IsMatch(const NFileReader& file) const
{
    const QByteArray head = file.Peek(0, OLD_MAGIC.size());
    const bool isMatch = head.startsWith(MAGIC) || head == OLD_MAGIC;
    return isMatch;
}

NArchiveReaderPtr NMikuFormat::Open(const NFileReaderPtr& file) const
{
    NArchiveReaderPtr reader = NMikuReader(file).Read();
    return reader;
}

}
