#include "NUnityAssets.h"

#include <QMap>
#include <QRegularExpression>

#include "NByteBuilder.h"
#include "NDdsHeader.h"
#include "NFileSource.h"
#include "NFmodSounds.h"
#include "NGamePack.h"
#include "NJoinedSource.h"
#include "NMemorySource.h"
#include "NNameDecoder.h"
#include "NPngImage.h"
#include "NProgramFile.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 LARGE_VERSION = 22; // with sizes of 64 bits
constexpr quint64 FIELD_ALIGNMENT = 4;
constexpr quint32 IS_ALIGNED = 0x4000;
constexpr quint64 MAX_NAME_SIZE = 4096;

constexpr qint32 KIND_TEXTURE = 28;
constexpr qint32 KIND_TEXT = 49;
constexpr qint32 KIND_SOUND = 83;
constexpr qint32 KIND_SCRIPT_DATA = 114;
constexpr qint32 KIND_FONT = 128;
constexpr qint32 KIND_MOVIE = 152;
constexpr qint32 KIND_VIDEO = 329;

[[nodiscard]] QString GetKindName(qint32 kind)
{
    static const QMap<qint32, QString> NAMES{ { 1, QStringLiteral("GameObject") }, { 21, QStringLiteral("Material") }, { 28, QStringLiteral("Texture2D") }, { 43, QStringLiteral("Mesh") }, { 48, QStringLiteral("Shader") }, { 49, QStringLiteral("TextAsset") }, { 72, QStringLiteral("ComputeShader") }, { 74, QStringLiteral("AnimationClip") }, { 83, QStringLiteral("AudioClip") }, { 84, QStringLiteral("RenderTexture") }, { 86, QStringLiteral("CustomRenderTexture") }, { 89, QStringLiteral("Cubemap") }, { 90, QStringLiteral("Avatar") }, { 91, QStringLiteral("AnimatorController") }, { 114, QStringLiteral("MonoBehaviour") }, { 115, QStringLiteral("MonoScript") }, { 117, QStringLiteral("Texture3D") }, { 121, QStringLiteral("Flare") }, { 128, QStringLiteral("Font") }, { 134, QStringLiteral("PhysicMaterial") }, { 142, QStringLiteral("AssetBundle") }, { 150, QStringLiteral("PreloadData") }, { 152, QStringLiteral("MovieTexture") }, { 156, QStringLiteral("TerrainData") }, { 187, QStringLiteral("Texture2DArray") }, { 188, QStringLiteral("CubemapArray") }, { 200, QStringLiteral("ShaderVariantCollection") }, { 206, QStringLiteral("BlendTree") }, { 213, QStringLiteral("Sprite") }, { 221, QStringLiteral("AnimatorOverrideController") }, { 238, QStringLiteral("NavMeshData") }, { 240, QStringLiteral("AudioMixer") }, { 243, QStringLiteral("AudioMixerGroup") }, { 245, QStringLiteral("AudioMixerSnapshot") }, { 258, QStringLiteral("LightProbes") }, { 271, QStringLiteral("SampleClip") }, { 290, QStringLiteral("AssetBundleManifest") }, { 319, QStringLiteral("AvatarMask") }, { 329, QStringLiteral("VideoClip") }, { 687078895, QStringLiteral("SpriteAtlas") } };
    const QString name = NAMES.value(kind, QStringLiteral("Class%1").arg(kind));
    return name;
}

// Assets of these kinds start with their name.
[[nodiscard]] bool HasNameFirst(qint32 kind)
{
    static const QSet<qint32> KINDS{ 21, 28, 43, 49, 72, 74, 83, 84, 86, 89, 90, 91, 115, 117, 121, 128, 134, 142, 150, 152, 156, 187, 188, 200, 213, 221, 238, 240, 258, 290, 319, 329, 687078895 };
    const bool hasName = KINDS.contains(kind);
    return hasName;
}

// Names that the descriptions only mention by their place in this list
[[nodiscard]] QByteArray GetCommonName(quint32 place)
{
    static constexpr char NAMES[] = "AABB\0AnimationClip\0AnimationCurve\0AnimationState\0Array\0Base\0BitField\0bitset\0bool\0char\0ColorRGBA\0Component\0data\0deque\0double\0dynamic_array\0FastPropertyName\0first\0float\0Font\0GameObject\0Generic Mono\0GradientNEW\0GUID\0GUIStyle\0int\0list\0long long\0map\0Matrix4x4f\0MdFour\0MonoBehaviour\0MonoScript\0m_ByteSize\0m_Curve\0m_EditorClassIdentifier\0m_EditorHideFlags\0m_Enabled\0m_ExtensionPtr\0m_GameObject\0m_Index\0m_IsArray\0m_IsStatic\0m_MetaFlag\0m_Name\0m_ObjectHideFlags\0m_PrefabInternal\0m_PrefabParentObject\0m_Script\0m_StaticEditorFlags\0m_Type\0m_Version\0Object\0pair\0PPtr<Component>\0PPtr<GameObject>\0PPtr<Material>\0PPtr<MonoBehaviour>\0PPtr<MonoScript>\0PPtr<Object>\0PPtr<Prefab>\0PPtr<Sprite>\0PPtr<TextAsset>\0PPtr<Texture>\0PPtr<Texture2D>\0PPtr<Transform>\0Prefab\0Quaternionf\0Rectf\0RectInt\0RectOffset\0second\0set\0short\0size\0SInt16\0SInt32\0SInt64\0SInt8\0staticvector\0string\0TextAsset\0TextMesh\0Texture\0Texture2D\0Transform\0TypelessData\0UInt16\0UInt32\0UInt64\0UInt8\0unsigned int\0unsigned long long\0unsigned short\0vector\0Vector2f\0Vector3f\0Vector4f\0m_ScriptingClassIdentifier\0Gradient\0Type*\0";
    const QByteArray name = place < sizeof(NAMES) ? QByteArray(NAMES + place) : QByteArray();
    return name;
}

// How to save a texture
enum class NPictureKind
{
    PIXELS, // as PNG
    DDS,
    KTX,
    ASTC,
    CRUNCH
};

struct NPictureFormat
{
    NPictureKind kind = NPictureKind::PIXELS;
    quint32 code = 0;      // DXGI_FORMAT, the number of OpenGL, or the size of a block
    quint32 blockSize = 0; // bytes for a pixel, or for a block
};

[[nodiscard]] std::optional<NPictureFormat> GetPictureFormat(qint64 format)
{
    static const QMap<qint64, NPictureFormat> FORMATS{
        { 1, { NPictureKind::PIXELS, 0, 1 } },
        { 2, { NPictureKind::PIXELS, 0, 2 } },
        { 3, { NPictureKind::PIXELS, 0, 3 } },
        { 4, { NPictureKind::PIXELS, 0, 4 } },
        { 5, { NPictureKind::PIXELS, 0, 4 } },
        { 7, { NPictureKind::PIXELS, 0, 2 } },
        { 10, { NPictureKind::DDS, 71, 8 } },
        { 12, { NPictureKind::DDS, 77, 16 } },
        { 13, { NPictureKind::PIXELS, 0, 2 } },
        { 14, { NPictureKind::PIXELS, 0, 4 } },
        { 24, { NPictureKind::DDS, 95, 16 } },
        { 25, { NPictureKind::DDS, 98, 16 } },
        { 26, { NPictureKind::DDS, 80, 8 } },
        { 27, { NPictureKind::DDS, 83, 16 } },
        { 28, { NPictureKind::CRUNCH, 0, 0 } },
        { 29, { NPictureKind::CRUNCH, 0, 0 } },
        { 30, { NPictureKind::KTX, 0x8C01, 0 } },
        { 31, { NPictureKind::KTX, 0x8C03, 0 } },
        { 32, { NPictureKind::KTX, 0x8C00, 0 } },
        { 33, { NPictureKind::KTX, 0x8C02, 0 } },
        { 34, { NPictureKind::KTX, 0x8D64, 8 } },
        { 41, { NPictureKind::KTX, 0x9270, 8 } },
        { 42, { NPictureKind::KTX, 0x9271, 8 } },
        { 43, { NPictureKind::KTX, 0x9272, 16 } },
        { 44, { NPictureKind::KTX, 0x9273, 16 } },
        { 45, { NPictureKind::KTX, 0x9274, 8 } },
        { 46, { NPictureKind::KTX, 0x9276, 8 } },
        { 47, { NPictureKind::KTX, 0x9278, 16 } },
        { 63, { NPictureKind::PIXELS, 0, 1 } },
        { 64, { NPictureKind::CRUNCH, 0, 0 } },
        { 65, { NPictureKind::CRUNCH, 0, 0 } },
    };
    constexpr std::array<quint32, 6> ASTC_BLOCKS{ 4, 5, 6, 8, 10, 12 };
    constexpr std::array<qint64, 3> ASTC_STARTS{ 48, 54, 66 };
    std::optional<NPictureFormat> result;
    const auto found = FORMATS.constFind(format);
    if(found != FORMATS.constEnd())
    {
        result = *found;
    }
    for(const qint64 start : ASTC_STARTS)
    {
        if(format >= start && format < start + static_cast<qint64>(ASTC_BLOCKS.size()))
        {
            result = NPictureFormat{ NPictureKind::ASTC, ASTC_BLOCKS[static_cast<size_t>(format - start)], 16 };
        }
    }
    return result;
}

// Changes one pixel to red, green, blue, and alpha.
void ConvertPixel(const quint8* in, quint8* out, qint64 format)
{
    const auto widen4 = [](int value)
    {
        return static_cast<quint8>((value & 0xF) * 0x11);
    };
    const int pair = in[0] | (format == 2 || format == 7 || format == 13 ? in[1] << 8 : 0);
    switch(format)
    {
    case 1: // only alpha
        out[0] = out[1] = out[2] = 0xFF;
        out[3] = in[0];
        break;
    case 2: // ARGB4444
        out[0] = widen4(pair >> 8);
        out[1] = widen4(pair >> 4);
        out[2] = widen4(pair);
        out[3] = widen4(pair >> 12);
        break;
    case 5: // ARGB32
        out[0] = in[1];
        out[1] = in[2];
        out[2] = in[3];
        out[3] = in[0];
        break;
    case 7: // RGB565
        out[0] = static_cast<quint8>((pair >> 11) << 3 | pair >> 13);
        out[1] = static_cast<quint8>((pair >> 5 & 0x3F) << 2 | (pair >> 9 & 3));
        out[2] = static_cast<quint8>((pair & 0x1F) << 3 | (pair >> 2 & 7));
        out[3] = 0xFF;
        break;
    case 13: // RGBA4444
        out[0] = widen4(pair >> 12);
        out[1] = widen4(pair >> 8);
        out[2] = widen4(pair >> 4);
        out[3] = widen4(pair);
        break;
    case 14: // BGRA32
        out[0] = in[2];
        out[1] = in[1];
        out[2] = in[0];
        out[3] = in[3];
        break;
    case 63: // only red
        out[0] = out[1] = out[2] = in[0];
        out[3] = 0xFF;
        break;
    default: // RGB24 and RGBA32
        out[0] = in[0];
        out[1] = in[1];
        out[2] = in[2];
        out[3] = format == 4 ? in[3] : 0xFF;
        break;
    }
}

[[nodiscard]] QByteArray ToBytes(const NByteBuilder& builder)
{
    return QByteArray(reinterpret_cast<const char*>(builder.GetBytes().data()), static_cast<qsizetype>(builder.GetBytes().size()));
}

[[nodiscard]] QByteArray MakeKtxHeader(quint32 code, quint32 width, quint32 height, quint32 size)
{
    constexpr quint32 ORDER_MARK = 0x04030201;
    constexpr quint32 WITHOUT_ALPHA = 0x1907;
    constexpr quint32 WITH_ALPHA = 0x1908;
    constexpr std::array<quint32, 5> OPAQUE_CODES{ 0x8C00, 0x8C01, 0x8D64, 0x9274, 0x9270 };
    const bool isOpaque = std::ranges::find(OPAQUE_CODES, code) != OPAQUE_CODES.end();
    NByteBuilder header;
    header.AddBytes(QByteArrayLiteral("\xABKTX 11\xBB\r\n\x1A\n"));
    for(const quint32 value : { ORDER_MARK, 0U, 1U, 0U, code, isOpaque ? WITHOUT_ALPHA : WITH_ALPHA, width, height, 0U, 0U, 1U, 1U, 0U, size })
    {
        header.AddLe(value);
    }
    const QByteArray bytes = ToBytes(header);
    return bytes;
}

[[nodiscard]] QByteArray MakeAstcHeader(quint32 blockSize, quint32 width, quint32 height)
{
    constexpr quint32 MAGIC = 0x5CA1AB13;
    NByteBuilder header;
    header.AddLe(MAGIC);
    header.AddU8(static_cast<quint8>(blockSize));
    header.AddU8(static_cast<quint8>(blockSize));
    header.AddU8(1);
    for(const quint32 size : { width, height, 1U })
    {
        header.AddU8(static_cast<quint8>(size));
        header.AddU8(static_cast<quint8>(size >> 8));
        header.AddU8(static_cast<quint8>(size >> 16));
    }
    const QByteArray bytes = ToBytes(header);
    return bytes;
}

}

// Reads the fields of the file one after another, in the byte order of the file.
class NUnityAssets::NCursor final
{
public:
    NCursor(NFileReaderPtr file, const NExtent& data, bool isBigEndian)
        : file(std::move(file))
        , start(data.offset)
        , end(data.offset + data.size)
        , position(data.offset)
        , isBigEndian(isBigEndian)
    {
    }

    [[nodiscard]] quint64 GetPosition() const
    {
        return this->position;
    }

    [[nodiscard]] quint64 GetLeft() const
    {
        return this->end - this->position;
    }

    void Skip(quint64 size)
    {
        if(size > GetLeft())
        {
            ThrowDamaged();
        }
        this->position += size;
    }

    void Align()
    {
        const quint64 rest = (this->position - this->start) % FIELD_ALIGNMENT;
        Skip(rest == 0 ? 0 : std::min(FIELD_ALIGNMENT - rest, GetLeft()));
    }

    [[nodiscard]] quint64 ReadNumber(size_t size)
    {
        constexpr size_t BUFFER_SIZE = 4096;
        if(size > GetLeft())
        {
            ThrowDamaged();
        }
        if(this->position < this->bufferStart || this->position + size > this->bufferStart + static_cast<quint64>(this->buffer.size()))
        {
            this->bufferStart = this->position;
            this->buffer = this->file->ReadBlock(this->position, std::min<quint64>(BUFFER_SIZE, GetLeft()));
        }
        quint64 value = 0;
        const qsizetype first = static_cast<qsizetype>(this->position - this->bufferStart);
        for(size_t index = 0; index < size; index++)
        {
            const size_t shift = 8 * (this->isBigEndian ? size - 1 - index : index);
            value |= static_cast<quint64>(static_cast<quint8>(this->buffer.at(first + static_cast<qsizetype>(index)))) << shift;
        }
        this->position += size;
        return value;
    }

    [[nodiscard]] qint32 ReadInt()
    {
        const qint32 value = static_cast<qint32>(ReadNumber(sizeof(qint32)));
        return value;
    }

    // A number of things that need at least itemSize bytes each
    [[nodiscard]] quint32 ReadCount(quint64 itemSize)
    {
        const quint32 count = static_cast<quint32>(ReadNumber(sizeof(quint32)));
        if(count * itemSize > GetLeft())
        {
            ThrowDamaged();
        }
        return count;
    }

    [[nodiscard]] QByteArray ReadCString()
    {
        QByteArray text;
        for(char letter = static_cast<char>(ReadNumber(1)); letter != '\0'; letter = static_cast<char>(ReadNumber(1)))
        {
            text += letter;
        }
        return text;
    }

    [[nodiscard]] QByteArray ReadBytes(quint64 size)
    {
        if(size > GetLeft())
        {
            ThrowDamaged();
        }
        const QByteArray data = this->file->ReadBlock(this->position, size);
        this->position += size;
        return data;
    }

private:
    NFileReaderPtr file;
    quint64 start;
    quint64 end;
    quint64 position;
    bool isBigEndian;
    QByteArray buffer;
    quint64 bufferStart = 0;
};

NUnityAssets::NUnityAssets(NPackedReader& reader, NFileReaderPtr file, NFindFile findFile)
    : reader(&reader)
    , file(std::move(file))
    , findFile(std::move(findFile))
{
}

bool NUnityAssets::IsMatch(const NFileReader& file)
{
    // There is no magic number, but the header has the size of the file.
    constexpr quint64 LARGE_HEADER_SIZE = 48;
    constexpr quint32 FIRST_VERSION = 6;
    constexpr quint32 LAST_VERSION = 40;
    const QByteArray head = file.Peek(0, LARGE_HEADER_SIZE);
    if(head.size() < static_cast<qsizetype>(LARGE_HEADER_SIZE))
    {
        return false;
    }
    NByteParser header(head);
    quint64 listSize = header.ReadBe32();
    quint64 size = header.ReadBe32();
    const quint32 version = header.ReadBe32();
    quint64 dataStart = header.ReadBe32();
    if(version >= LARGE_VERSION)
    {
        header.Skip(4);
        listSize = header.ReadBe32();
        size = header.ReadBe64();
        dataStart = header.ReadBe64();
    }
    return version >= FIRST_VERSION && version <= LAST_VERSION && size == file.GetSize() && listSize > 0 && listSize < size && dataStart <= size;
}

size_t NUnityAssets::AddFiles()
{
    ReadHeader();
    size_t count = 0;
    for(const NAsset& asset : this->assets)
    {
        try
        {
            count += AddAsset(asset) ? 1 : 0;
        }
        catch(const NArchiveError& error)
        {
            if(error.GetKind() != NArchiveErrorKind::DAMAGED)
            {
                throw;
            }
            // One asset that this app does not understand must not hide the others.
            NGamePack::AddStored(*this->reader, this->file, MakePath(asset, QString::number(asset.id), QStringLiteral("dat")), asset.data);
            count++;
        }
    }
    return count;
}

void NUnityAssets::ReadHeader()
{
    constexpr quint32 HEADER_WITH_ORDER = 9;
    constexpr quint64 HEADER_SIZE = 16;
    constexpr quint64 LARGE_HEADER_SIZE = 48;
    NByteParser header(this->file->ReadBlock(0, LARGE_HEADER_SIZE));
    quint64 listSize = header.ReadBe32();
    quint64 size = header.ReadBe32();
    this->version = header.ReadBe32();
    this->dataStart = header.ReadBe32();
    this->listStart = HEADER_SIZE;
    if(this->version >= HEADER_WITH_ORDER)
    {
        this->isBigEndian = header.ReadU8() != 0;
        header.Skip(3);
        this->listStart = header.GetPos();
    }
    if(this->version >= LARGE_VERSION)
    {
        listSize = header.ReadBe32();
        size = header.ReadBe64();
        this->dataStart = header.ReadBe64();
        this->listStart = LARGE_HEADER_SIZE;
    }
    else if(this->version < HEADER_WITH_ORDER)
    {
        this->listStart = size - listSize;
        this->isBigEndian = NByteParser(this->file->ReadBlock(this->listStart, 1)).ReadU8() != 0;
        this->listStart++;
    }
    if(this->listStart > this->file->GetSize())
    {
        ThrowDamaged();
    }
    NCursor cursor(this->file, { this->listStart, this->file->GetSize() - this->listStart }, this->isBigEndian);
    ReadKinds(cursor);
    ReadAssets(cursor);
}

void NUnityAssets::ReadKinds(NCursor& cursor)
{
    constexpr quint32 WITH_UNITY_VERSION = 7;
    constexpr quint32 WITH_PLATFORM = 8;
    constexpr quint32 WITH_CHOICE = 13;
    static const QRegularExpression VERSION(QStringLiteral("^(\\d+)\\.(\\d+)"));
    if(this->version >= WITH_UNITY_VERSION)
    {
        const QRegularExpressionMatch match = VERSION.match(QString::fromLatin1(cursor.ReadCString()));
        this->majorVersion = match.captured(1).toInt();
        this->minorVersion = match.captured(2).toInt();
    }
    if(this->version >= WITH_PLATFORM)
    {
        cursor.Skip(sizeof(quint32));
    }
    this->hasNodes = this->version < WITH_CHOICE || cursor.ReadNumber(1) != 0;
    const quint32 count = cursor.ReadCount(sizeof(quint32));
    for(quint32 index = 0; index < count; index++)
    {
        this->kinds.push_back(ReadKind(cursor, false));
    }
}

NUnityAssets::NKind NUnityAssets::ReadKind(NCursor& cursor, bool isReference) const
{
    constexpr quint32 WITH_HASHES = 13;
    constexpr quint32 WITH_MARK = 16;
    constexpr quint32 WITH_SCRIPT = 17;
    constexpr quint32 WITH_REFERENCES = 21;
    constexpr quint64 HASH_SIZE = 16;
    NKind kind;
    kind.number = cursor.ReadInt();
    qint16 script = -1;
    if(this->version >= WITH_MARK)
    {
        cursor.Skip(1);
    }
    if(this->version >= WITH_SCRIPT)
    {
        script = static_cast<qint16>(cursor.ReadNumber(sizeof(qint16)));
    }
    if(this->version >= WITH_HASHES)
    {
        const bool isScript = (this->version < WITH_MARK && kind.number < 0) || (this->version >= WITH_MARK && kind.number == KIND_SCRIPT_DATA) || (isReference && script >= 0);
        cursor.Skip(isScript ? 2 * HASH_SIZE : HASH_SIZE);
    }
    if(this->hasNodes)
    {
        kind.nodes = ReadNodes(cursor, this->version);
        if(this->version >= WITH_REFERENCES)
        {
            if(isReference)
            {
                for(int index = 0; index < 3; index++)
                {
                    static_cast<void>(cursor.ReadCString());
                }
            }
            else
            {
                const quint64 count = cursor.ReadCount(sizeof(quint32));
                cursor.Skip(count * sizeof(quint32));
            }
        }
    }
    return kind;
}

std::vector<NUnityAssets::NNode> NUnityAssets::ReadNodes(NCursor& cursor, quint32 version)
{
    constexpr quint32 FIRST_TABLE = 10;
    constexpr quint32 WITH_TABLE = 12;
    constexpr quint32 WITH_REFERENCE_HASH = 19;
    constexpr quint32 IS_COMMON = 0x80000000;
    constexpr quint64 NODE_SIZE = 24;
    std::vector<NNode> nodes;
    if(version < WITH_TABLE && version != FIRST_TABLE)
    {
        ReadOldNode(cursor, nodes, 0);
        return nodes;
    }
    const quint64 nodeSize = version >= WITH_REFERENCE_HASH ? NODE_SIZE + sizeof(quint64) : NODE_SIZE;
    const quint32 count = cursor.ReadCount(nodeSize);
    const quint32 textSize = cursor.ReadCount(1);
    std::vector<std::pair<quint32, quint32>> names;
    for(quint32 index = 0; index < count; index++)
    {
        NNode node;
        cursor.Skip(2);
        node.level = static_cast<int>(cursor.ReadNumber(1));
        node.isArray = (cursor.ReadNumber(1) & 1) != 0;
        const quint32 type = static_cast<quint32>(cursor.ReadInt());
        names.emplace_back(type, static_cast<quint32>(cursor.ReadInt()));
        node.size = cursor.ReadInt();
        cursor.Skip(sizeof(quint32));
        node.flags = static_cast<quint32>(cursor.ReadInt());
        cursor.Skip(nodeSize - NODE_SIZE);
        nodes.push_back(std::move(node));
    }
    const QByteArray texts = cursor.ReadBytes(textSize);
    const auto getName = [&texts](quint32 place)
    {
        QByteArray name;
        if(place & IS_COMMON)
        {
            name = GetCommonName(place & ~IS_COMMON);
        }
        else if(place < static_cast<quint32>(texts.size()))
        {
            name = QByteArray(texts.constData() + place);
        }
        return name;
    };
    for(size_t index = 0; index < nodes.size(); index++)
    {
        nodes[index].type = getName(names[index].first);
        nodes[index].name = getName(names[index].second);
    }
    return nodes;
}

void NUnityAssets::ReadOldNode(NCursor& cursor, std::vector<NNode>& nodes, int level)
{
    constexpr int MAX_LEVEL = 64;
    constexpr size_t MAX_NODES = 1'000'000;
    if(level > MAX_LEVEL || nodes.size() > MAX_NODES)
    {
        ThrowDamaged();
    }
    NNode node;
    node.level = level;
    node.type = cursor.ReadCString();
    node.name = cursor.ReadCString();
    node.size = cursor.ReadInt();
    cursor.Skip(sizeof(quint32));
    node.isArray = cursor.ReadInt() != 0;
    cursor.Skip(sizeof(quint32));
    node.flags = static_cast<quint32>(cursor.ReadInt());
    nodes.push_back(std::move(node));
    const quint32 count = cursor.ReadCount(1);
    for(quint32 index = 0; index < count; index++)
    {
        ReadOldNode(cursor, nodes, level + 1);
    }
}

void NUnityAssets::ReadAssets(NCursor& cursor)
{
    constexpr quint32 FIRST_CHOICE = 7;
    constexpr quint32 WITH_LARGE_IDS = 14;
    constexpr quint32 WITH_KIND_INDEX = 16;
    constexpr quint32 WITH_MARK = 15;
    constexpr quint64 MIN_ASSET_SIZE = 16;
    bool hasLargeIds = this->version >= WITH_LARGE_IDS;
    if(this->version >= FIRST_CHOICE && !hasLargeIds)
    {
        hasLargeIds = cursor.ReadInt() != 0;
    }
    const quint32 count = cursor.ReadCount(MIN_ASSET_SIZE);
    for(quint32 index = 0; index < count; index++)
    {
        NAsset asset;
        if(this->version >= WITH_LARGE_IDS)
        {
            // Counted from the start of the file, like all places outside of assets
            const quint64 rest = cursor.GetPosition() % FIELD_ALIGNMENT;
            cursor.Skip(rest == 0 ? 0 : FIELD_ALIGNMENT - rest);
        }
        asset.id = hasLargeIds ? static_cast<qint64>(cursor.ReadNumber(sizeof(qint64))) : cursor.ReadInt();
        asset.data.offset = this->dataStart + cursor.ReadNumber(this->version >= LARGE_VERSION ? sizeof(quint64) : sizeof(quint32));
        asset.data.size = cursor.ReadNumber(sizeof(quint32));
        const qint32 kind = cursor.ReadInt();
        if(this->version >= WITH_KIND_INDEX)
        {
            asset.kindIndex = static_cast<quint32>(kind);
        }
        else
        {
            const auto found = std::ranges::find(this->kinds, kind, &NKind::number);
            asset.kindIndex = found == this->kinds.end() ? SIZE_MAX : static_cast<size_t>(found - this->kinds.begin());
            asset.kind = static_cast<qint16>(cursor.ReadNumber(sizeof(qint16)));
            cursor.Skip(sizeof(quint16)); // whether it is deleted, or the number of a script
            cursor.Skip(this->version == WITH_MARK ? 1 : 0);
        }
        if(this->version == WITH_KIND_INDEX)
        {
            cursor.Skip(sizeof(quint16) + 1);
        }
        if(asset.kindIndex < this->kinds.size())
        {
            asset.kind = this->version >= WITH_KIND_INDEX ? this->kinds[asset.kindIndex].number : asset.kind;
        }
        if(asset.data.offset > this->file->GetSize() || asset.data.size > this->file->GetSize() - asset.data.offset)
        {
            ThrowDamaged();
        }
        this->assets.push_back(asset);
    }
}

NUnityAssets::NFields NUnityAssets::FindFields(const NAsset& asset, bool isNameEnough) const
{
    if(asset.kindIndex >= this->kinds.size() || this->kinds[asset.kindIndex].nodes.empty())
    {
        NFields known = FindKnownFields(asset);
        return known;
    }
    const std::vector<NNode>& nodes = this->kinds[asset.kindIndex].nodes;
    NFields fields;
    const bool hasName = std::ranges::any_of(nodes, [](const NNode& node)
                                             {
                                                 return node.level == 1 && node.name == "m_Name";
                                             });
    if(!hasName)
    {
        return fields;
    }
    NCursor cursor(this->file, asset.data, this->isBigEndian);
    quint64 steps = 0;
    const auto findEnd = [&nodes](size_t index)
    {
        size_t end = index + 1;
        while(end < nodes.size() && nodes[end].level > nodes[index].level)
        {
            end++;
        }
        return end;
    };
    // path is empty inside of lists, whose fields are only skipped.
    const std::function<void(size_t, const QByteArray&)> walk = [&](size_t index, const QByteArray& path)
    {
        constexpr quint64 MAX_STEPS = 50'000'000;
        const NNode& node = nodes[index];
        const size_t end = findEnd(index);
        steps++;
        if(steps > MAX_STEPS)
        {
            ThrowDamaged();
        }
        if((node.isArray || node.type == "TypelessData") && end > index + 2)
        {
            const size_t item = index + 2; // behind the count
            const quint32 count = cursor.ReadCount(1);
            if(findEnd(item) == item + 1 && nodes[item].size > 0)
            {
                const quint64 size = static_cast<quint64>(count) * static_cast<quint64>(nodes[item].size);
                if(!path.isEmpty())
                {
                    fields.insert_or_assign(path, NExtent{ cursor.GetPosition(), size });
                }
                cursor.Skip(size);
            }
            else
            {
                for(quint32 number = 0; number < count; number++)
                {
                    walk(item, QByteArray());
                }
            }
        }
        else if(end == index + 1)
        {
            const quint64 size = static_cast<quint64>(std::max(node.size, 0));
            if(!path.isEmpty())
            {
                fields.insert_or_assign(path, NExtent{ cursor.GetPosition(), size });
            }
            cursor.Skip(size);
        }
        else
        {
            for(size_t child = index + 1; child < end; child = findEnd(child))
            {
                // The list in a text or a list has no name of its own.
                walk(child, path.isEmpty() || nodes[child].isArray ? path : path + '.' + nodes[child].name);
            }
        }
        if(node.flags & IS_ALIGNED)
        {
            cursor.Align();
        }
    };
    for(size_t index = 1; index < nodes.size() && !(isNameEnough && fields.contains("m_Name")); index = findEnd(index))
    {
        walk(index, nodes[index].name);
    }
    return fields;
}

bool NUnityAssets::IsAtLeast(int major, int minor) const
{
    const bool isAtLeast = std::pair(this->majorVersion, this->minorVersion) >= std::pair(major, minor);
    return isAtLeast;
}

// Finished games have no descriptions, so the fields that matter are known here.
NUnityAssets::NFields NUnityAssets::FindKnownFields(const NAsset& asset) const
{
    NFields fields;
    NCursor cursor(this->file, asset.data, this->isBigEndian);
    const auto readField = [&fields, &cursor](const QByteArray& name, quint64 size)
    {
        fields.insert_or_assign(name, NExtent{ cursor.GetPosition(), size });
        cursor.Skip(size);
    };
    const auto readText = [&readField, &cursor](const QByteArray& name)
    {
        readField(name, cursor.ReadCount(1));
        cursor.Align();
    };
    const auto readStream = [this, &readField, &readText](const QByteArray& name)
    {
        readField(name + ".offset", IsAtLeast(2020, 1) ? sizeof(quint64) : sizeof(quint32));
        readField(name + ".size", sizeof(quint32));
        readText(name + ".path");
    };
    if(asset.kind == KIND_SCRIPT_DATA)
    {
        // An object, a mark, and the script, before the name
        const quint64 pointerSize = this->version >= 14 ? 12 : 8;
        cursor.Skip(pointerSize + FIELD_ALIGNMENT + pointerSize);
        readText("m_Name");
        return fields;
    }
    if(!HasNameFirst(asset.kind))
    {
        return fields;
    }
    readText("m_Name");
    if(asset.kind == KIND_TEXT)
    {
        readText("m_Script");
    }
    else if(asset.kind == KIND_SOUND && IsAtLeast(5, 0))
    {
        constexpr quint64 START_SIZE = 20; // how to load it, channels, frequency, bits, and length
        cursor.Skip(START_SIZE + FIELD_ALIGNMENT + sizeof(quint32) + FIELD_ALIGNMENT);
        readText("m_Resource.m_Source");
        readField("m_Resource.m_Offset", sizeof(quint64));
        readField("m_Resource.m_Size", sizeof(quint64));
    }
    else if(asset.kind == KIND_TEXTURE)
    {
        if(IsAtLeast(2017, 3))
        {
            cursor.Skip(sizeof(quint32));
            cursor.Skip(IsAtLeast(2020, 2) ? 2 : 1);
            cursor.Align();
        }
        readField("m_Width", sizeof(quint32));
        readField("m_Height", sizeof(quint32));
        cursor.Skip(sizeof(quint32));
        cursor.Skip(IsAtLeast(2020, 1) ? sizeof(quint32) : 0);
        readField("m_TextureFormat", sizeof(quint32));
        size_t marks = 1; // whether the texture can be read
        if(IsAtLeast(5, 2))
        {
            readField("m_MipCount", sizeof(quint32));
        }
        else
        {
            marks++;
        }
        marks += (IsAtLeast(2020, 1) ? 1U : 0U) + (IsAtLeast(2019, 3) ? 1U : 0U);
        cursor.Skip(marks);
        if(IsAtLeast(2022, 2))
        {
            cursor.Align();
            readText("m_MipmapLimitGroupName");
        }
        const bool hasReadAllowed = IsAtLeast(3, 0) && !IsAtLeast(5, 5);
        cursor.Skip((hasReadAllowed ? 1U : 0U) + (IsAtLeast(2018, 2) ? 1U : 0U));
        cursor.Align();
        cursor.Skip(IsAtLeast(2018, 2) ? sizeof(quint32) : 0);
        // The number of pictures and their kind, and how to draw them
        const size_t settings = 2 + (IsAtLeast(2017, 0) ? 6 : 4) + (IsAtLeast(3, 0) ? 1 : 0) + (IsAtLeast(3, 5) ? 1 : 0);
        cursor.Skip(settings * sizeof(quint32));
        if(IsAtLeast(2020, 2))
        {
            readText("m_PlatformBlob");
        }
        readText("image data");
        if(IsAtLeast(5, 3))
        {
            readStream("m_StreamData");
        }
    }
    return fields;
}

qint64 NUnityAssets::ReadNumber(const NFields& fields, const QByteArray& name) const
{
    const auto field = fields.find(name);
    qint64 value = 0;
    if(field != fields.end() && field->second.size <= sizeof(quint64))
    {
        value = static_cast<qint64>(NCursor(this->file, field->second, this->isBigEndian).ReadNumber(static_cast<size_t>(field->second.size)));
    }
    return value;
}

QByteArray NUnityAssets::ReadString(const NFields& fields, const QByteArray& name) const
{
    const auto field = fields.find(name);
    const QByteArray text = field == fields.end() || field->second.size > MAX_NAME_SIZE ? QByteArray() : this->file->ReadBlock(field->second.offset, field->second.size);
    return text;
}

QString NUnityAssets::MakePath(const NAsset& asset, const QString& name, const QString& suffix)
{
    const QString start = GetKindName(asset.kind) + QLatin1Char('/') + NProgramFile::CleanName(NGamePack::CleanPath(name));
    QString path = start + QLatin1Char('.') + suffix;
    if(this->usedPaths.contains(path.toLower()))
    {
        path = start + QLatin1Char('_') + QString::number(asset.id) + QLatin1Char('.') + suffix;
    }
    this->usedPaths.insert(path.toLower());
    return path;
}

std::pair<NFileReaderPtr, NExtent> NUnityAssets::FindStream(const NFields& fields, const QByteArray& prefix) const
{
    const bool isSound = prefix == "m_Resource" || prefix == "m_ExternalResources";
    const QByteArray path = ReadString(fields, prefix + (isSound ? ".m_Source" : ".path"));
    std::pair<NFileReaderPtr, NExtent> stream;
    if(!path.isEmpty())
    {
        stream.first = this->findFile(NNameDecoder::Decode(path).section(QLatin1Char('/'), -1));
        stream.second.offset = static_cast<quint64>(ReadNumber(fields, prefix + (isSound ? ".m_Offset" : ".offset")));
        stream.second.size = static_cast<quint64>(ReadNumber(fields, prefix + (isSound ? ".m_Size" : ".size")));
        if(stream.first && (stream.second.offset > stream.first->GetSize() || stream.second.size > stream.first->GetSize() - stream.second.offset))
        {
            stream.first.reset();
        }
    }
    return stream;
}

bool NUnityAssets::AddAsset(const NAsset& asset)
{
    const bool isKnown = asset.kind == KIND_TEXTURE || asset.kind == KIND_TEXT || asset.kind == KIND_SOUND || asset.kind == KIND_FONT || asset.kind == KIND_MOVIE || asset.kind == KIND_VIDEO;
    const NFields fields = FindFields(asset, !isKnown);
    if(!fields.contains("m_Name"))
    {
        return false; // a part of a scene, which only means something together with the others
    }
    const QByteArray storedName = ReadString(fields, "m_Name");
    const QString name = storedName.isEmpty() ? QString::number(asset.id) : NNameDecoder::Decode(storedName);
    if(asset.kind == KIND_TEXTURE)
    {
        AddPicture(fields, asset, name);
        return true;
    }
    std::pair<NFileReaderPtr, NExtent> content{ this->file, asset.data };
    QString suffix = QStringLiteral("dat");
    static const std::map<qint32, QByteArray> CONTENT_FIELDS{ { KIND_TEXT, "m_Script" }, { KIND_FONT, "m_FontData" }, { KIND_MOVIE, "m_MovieData" }, { KIND_SOUND, "m_AudioData" } };
    const auto fieldName = CONTENT_FIELDS.find(asset.kind);
    const auto field = fieldName == CONTENT_FIELDS.end() ? fields.end() : fields.find(fieldName->second);
    if(field != fields.end() && field->second.size > 0)
    {
        content.second = field->second;
        suffix.clear();
    }
    else if(asset.kind == KIND_SOUND || asset.kind == KIND_VIDEO)
    {
        const std::pair<NFileReaderPtr, NExtent> stream = FindStream(fields, asset.kind == KIND_SOUND ? "m_Resource" : "m_ExternalResources");
        if(stream.first)
        {
            content = stream;
            suffix.clear();
        }
    }
    if(suffix.isEmpty())
    {
        suffix = NProgramFile::GuessSuffix(*content.first, content.second);
        const QByteArray head = content.first->Peek(content.second.offset, 8);
        if(head.startsWith(QByteArrayView(NFmodSounds::MARK)) && AddSound(content.first, content.second, asset, name))
        {
            return true;
        }
        if(head.startsWith("FSB"))
        {
            suffix = QStringLiteral("fsb");
        }
        else if(head.sliced(std::min<qsizetype>(head.size(), 4)).startsWith("ftyp"))
        {
            suffix = asset.kind == KIND_SOUND ? QStringLiteral("m4a") : QStringLiteral("mp4");
        }
        else if(asset.kind == KIND_TEXT && suffix == QLatin1StringView("bin"))
        {
            suffix = QStringLiteral("txt");
        }
    }
    // Names of texts often have their real suffix.
    const bool hasSuffix = asset.kind == KIND_TEXT && name.contains(QLatin1Char('.')) && !name.endsWith(QLatin1Char('.'));
    const QString path = hasSuffix ? MakePath(asset, name.section(QLatin1Char('.'), 0, -2), name.section(QLatin1Char('.'), -1)) : MakePath(asset, name, suffix);
    NGamePack::AddStored(*this->reader, content.first, path, content.second);
    return true;
}

// Adds a sound of FMOD in a form that other programs can play. Returns false if it is damaged.
bool NUnityAssets::AddSound(const NFileReaderPtr& source, const NExtent& data, const NAsset& asset, const QString& name)
{
    try
    {
        const auto sounds = std::make_shared<const NFmodSounds>(source, data.offset);
        if(sounds->GetCount() != 1)
        {
            return false;
        }
        NGamePack::AddMade(*this->reader, MakePath(asset, name, sounds->GetSuffix()), NArchiveEntry::UNKNOWN_SIZE, [sounds]
                           {
                               const QByteArray made = sounds->MakeFile(0);
                               return made;
                           });
        return true;
    }
    catch(const NArchiveError&)
    {
        return false;
    }
}

void NUnityAssets::AddPicture(const NFields& fields, const NAsset& asset, const QString& name)
{
    constexpr qint64 MAX_SIZE = 32768;
    const qint64 width = ReadNumber(fields, "m_Width");
    const qint64 height = ReadNumber(fields, "m_Height");
    const qint64 formatNumber = ReadNumber(fields, "m_TextureFormat");
    const std::optional<NPictureFormat> format = GetPictureFormat(formatNumber);
    std::pair<NFileReaderPtr, NExtent> pixels{ this->file, {} };
    const auto field = fields.find("image data");
    if(field != fields.end())
    {
        pixels.second = field->second;
    }
    if(pixels.second.size == 0)
    {
        pixels = FindStream(fields, "m_StreamData");
    }
    const bool isPlain = format && format->kind == NPictureKind::PIXELS;
    const bool isUsable = format && pixels.first && pixels.second.size > 0 && width > 0 && height > 0 && width <= MAX_SIZE && height <= MAX_SIZE;
    if(!isUsable || (isPlain && static_cast<quint64>(width * height * format->blockSize) > pixels.second.size))
    {
        NGamePack::AddStored(*this->reader, this->file, MakePath(asset, name, QStringLiteral("dat")), asset.data);
        return;
    }
    if(isPlain)
    {
        NGamePack::AddMade(*this->reader, MakePath(asset, name, QStringLiteral("png")), NArchiveEntry::UNKNOWN_SIZE, [pixels, width, height, formatNumber, pixelSize = format->blockSize]
                           {
                               const size_t rowSize = static_cast<size_t>(width) * NPngImage::PIXEL_SIZE;
                               const QByteArray stored = pixels.first->ReadBlock(pixels.second.offset, static_cast<quint64>(width * height * pixelSize));
                               std::vector<quint8> picture(rowSize * static_cast<size_t>(height));
                               for(qint64 index = 0; index < width * height; index++)
                               {
                                   // The first row is the lowest one.
                                   const size_t row = static_cast<size_t>(height - 1 - index / width);
                                   ConvertPixel(reinterpret_cast<const quint8*>(stored.constData()) + index * pixelSize, picture.data() + row * rowSize + static_cast<size_t>(index % width) * NPngImage::PIXEL_SIZE, formatNumber);
                               }
                               const QByteArray png = NPngImage::Make(static_cast<quint32>(width), static_cast<quint32>(height), picture);
                               return png;
                           });
        return;
    }

    // The data stays as it is, behind a header that other programs know.
    const quint32 columns = static_cast<quint32>(width);
    const quint32 rows = static_cast<quint32>(height);
    QByteArray header;
    QString suffix;
    quint64 size = pixels.second.size;
    constexpr quint32 BLOCK_WIDTH = 4;
    switch(format->kind)
    {
    case NPictureKind::DDS:
        suffix = QStringLiteral("dds");
        header = NDdsHeader::Make({ columns, rows, static_cast<quint32>(std::max<qint64>(ReadNumber(fields, "m_MipCount"), 1)), format->code, false });
        break;
    case NPictureKind::KTX:
        suffix = QStringLiteral("ktx");
        if(format->blockSize > 0)
        {
            size = std::min<quint64>(size, static_cast<quint64>((columns + BLOCK_WIDTH - 1) / BLOCK_WIDTH) * ((rows + BLOCK_WIDTH - 1) / BLOCK_WIDTH) * format->blockSize);
        }
        header = MakeKtxHeader(format->code, columns, rows, static_cast<quint32>(size));
        break;
    case NPictureKind::ASTC:
        suffix = QStringLiteral("astc");
        size = std::min<quint64>(size, static_cast<quint64>((columns + format->code - 1) / format->code) * ((rows + format->code - 1) / format->code) * format->blockSize);
        header = MakeAstcHeader(format->code, columns, rows);
        break;
    default:
        suffix = QStringLiteral("crn");
        break;
    }
    NArchiveEntry entry;
    entry.path = MakePath(asset, name, suffix);
    entry.size = static_cast<qint64>(size) + header.size();
    const quint64 totalSize = static_cast<quint64>(entry.size);
    this->reader->AddFile(std::move(entry), totalSize, std::nullopt, [pixels, header, size]
                          {
                              std::vector<NStreamPart> parts(2);
                              parts[0].size = static_cast<quint64>(header.size());
                              parts[0].open = [header]
                              {
                                  return std::make_unique<NMemorySource>(header);
                              };
                              parts[1].size = size;
                              parts[1].open = [pixels, size]
                              {
                                  return std::make_unique<NFileSource>(pixels.first, pixels.second.offset, size);
                              };
                              NSourcePtr source = std::make_unique<NJoinedSource>(std::move(parts));
                              return source;
                          });
}

}
