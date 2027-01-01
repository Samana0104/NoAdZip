#include "NUnityAssetsWriter.h"

#include "NByteBuilder.h"
#include "NPackField.h"
#include "NPngImage.h"

namespace NoAdZip
{

namespace
{

constexpr size_t FIELD_ALIGNMENT = 4;
constexpr quint64 ASSET_ALIGNMENT = 8;

// One field of a kind of asset. Fields of a higher level belong to the one before them.
struct NNode
{
    quint8 level = 0;
    const char* type = nullptr;
    const char* name = nullptr;
    qint32 size = -1; // -1 if it differs
    bool isArray = false;
    bool isAligned = false; // the next field starts at a multiple of 4
};

void AddNumber(std::vector<NNode>& nodes, const char* type, const char* name, qint32 size = 4, quint8 level = 1, bool isAligned = false)
{
    nodes.push_back({ level, type, name, size, false, isAligned });
}

void AddStringNodes(std::vector<NNode>& nodes, const char* name, quint8 level = 1)
{
    nodes.push_back({ level, "string", name });
    nodes.push_back({ static_cast<quint8>(level + 1), "Array", "Array", -1, true, true });
    AddNumber(nodes, "int", "size", 4, static_cast<quint8>(level + 2));
    AddNumber(nodes, "char", "data", 1, static_cast<quint8>(level + 2));
}

[[nodiscard]] std::vector<NNode> MakeTextNodes()
{
    std::vector<NNode> nodes{ { 0, "TextAsset", "Base" } };
    AddStringNodes(nodes, "m_Name");
    AddStringNodes(nodes, "m_Script");
    return nodes;
}

[[nodiscard]] std::vector<NNode> MakeTextureNodes()
{
    constexpr qint32 SETTINGS_SIZE = 24;
    std::vector<NNode> nodes{ { 0, "Texture2D", "Base" } };
    AddStringNodes(nodes, "m_Name");
    AddNumber(nodes, "int", "m_ForcedFallbackFormat");
    AddNumber(nodes, "bool", "m_DownscaleFallback", 1, 1, true);
    for(const char* const name : { "m_Width", "m_Height", "m_CompleteImageSize", "m_TextureFormat", "m_MipCount" })
    {
        AddNumber(nodes, "int", name);
    }
    AddNumber(nodes, "bool", "m_IsReadable", 1);
    AddNumber(nodes, "bool", "m_IgnoreMasterTextureLimit", 1);
    AddNumber(nodes, "bool", "m_IsPreProcessed", 1);
    AddNumber(nodes, "bool", "m_StreamingMipmaps", 1, 1, true);
    for(const char* const name : { "m_StreamingMipmapsPriority", "m_ImageCount", "m_TextureDimension" })
    {
        AddNumber(nodes, "int", name);
    }
    AddNumber(nodes, "GLTextureSettings", "m_TextureSettings", SETTINGS_SIZE);
    AddNumber(nodes, "int", "m_FilterMode", 4, 2);
    AddNumber(nodes, "int", "m_Aniso", 4, 2);
    AddNumber(nodes, "float", "m_MipBias", 4, 2);
    for(const char* const name : { "m_WrapU", "m_WrapV", "m_WrapW" })
    {
        AddNumber(nodes, "int", name, 4, 2);
    }
    AddNumber(nodes, "int", "m_LightmapFormat");
    AddNumber(nodes, "int", "m_ColorSpace");
    nodes.push_back({ 1, "TypelessData", "image data", -1, true, true });
    AddNumber(nodes, "int", "size", 4, 2);
    AddNumber(nodes, "UInt8", "data", 1, 2);
    nodes.push_back({ 1, "StreamingInfo", "m_StreamData" });
    AddNumber(nodes, "unsigned int", "offset", 4, 2);
    AddNumber(nodes, "unsigned int", "size", 4, 2);
    AddStringNodes(nodes, "path", 2);
    return nodes;
}

void AddKind(NByteBuilder& out, quint32 number, const std::vector<NNode>& nodes)
{
    constexpr quint16 NO_SCRIPT = 0xFFFF;
    constexpr qsizetype HASH_SIZE = 16;
    constexpr quint16 NODE_VERSION = 1;
    constexpr quint32 IS_ALIGNED = 0x4000;
    out.AddLe(number);
    out.AddU8(0);
    out.AddLe(NO_SCRIPT);
    out.AddBytes(QByteArray(HASH_SIZE, '\0'));
    QByteArray names;
    NByteBuilder list;
    const auto addName = [&names, &list](const char* name)
    {
        const QByteArray text = QByteArray(name) + '\0';
        qsizetype pos = names.startsWith(text) ? 0 : names.indexOf('\0' + text) + 1;
        if(pos == 0 && !names.startsWith(text))
        {
            pos = names.size();
            names += text;
        }
        list.AddLe(static_cast<quint32>(pos));
    };
    for(size_t index = 0; index < nodes.size(); index++)
    {
        const NNode& node = nodes[index];
        list.AddLe(NODE_VERSION);
        list.AddU8(node.level);
        list.AddU8(node.isArray ? 1 : 0);
        addName(node.type);
        addName(node.name);
        list.AddLe(static_cast<quint32>(node.size));
        list.AddLe(static_cast<quint32>(index));
        list.AddLe(node.isAligned ? IS_ALIGNED : 0);
        list.AddLe(quint64{ 0 }); // the hash of another kind
    }
    out.AddLe(static_cast<quint32>(nodes.size()));
    out.AddLe(static_cast<quint32>(names.size()));
    out.AddBytes(list.GetBytes());
    out.AddBytes(names);
    out.AddLe(quint32{ 0 }); // other kinds that this one needs
}

void AddString(NByteBuilder& out, const QByteArray& text)
{
    out.AddLe(static_cast<quint32>(text.size()));
    out.AddBytes(text);
    out.Pad(FIELD_ALIGNMENT);
}

// Everything up to the pixels
[[nodiscard]] NByteBuilder MakeTextureStart(const QByteArray& name, const NPixels& picture)
{
    constexpr quint32 FALLBACK = 4;
    constexpr quint32 RGBA = 4;
    constexpr quint32 FLAT = 2;
    constexpr quint32 SMOOTH = 1;
    constexpr quint32 SRGB = 1;
    constexpr quint32 LIGHTMAP_FORMAT = 6;
    constexpr int WRAP_COUNT = 3;
    const quint32 size = static_cast<quint32>(picture.data.size());
    NByteBuilder out;
    AddString(out, name);
    out.AddLe(FALLBACK);
    out.AddLe(quint32{ 0 });
    for(const quint32 number : { picture.width, picture.height, size, RGBA, quint32{ 1 } })
    {
        out.AddLe(number);
    }
    out.AddU8(1); // scripts can read it
    out.Pad(FIELD_ALIGNMENT);
    for(const quint32 number : { quint32{ 0 }, quint32{ 1 }, FLAT, SMOOTH, quint32{ 1 } })
    {
        out.AddLe(number);
    }
    out.AddLe(std::bit_cast<quint32>(0.0F));
    for(int index = 0; index < WRAP_COUNT; index++)
    {
        out.AddLe(quint32{ 0 });
    }
    out.AddLe(LIGHTMAP_FORMAT);
    out.AddLe(SRGB);
    out.AddLe(size);
    return out;
}

// The first row of textures is the lowest one.
void TurnOver(NPixels& picture)
{
    const size_t rowSize = picture.width * NPngImage::PIXEL_SIZE;
    for(size_t row = 0; row < picture.height / 2; row++)
    {
        const auto upper = picture.data.begin() + static_cast<ptrdiff_t>(row * rowSize);
        std::swap_ranges(upper, upper + static_cast<ptrdiff_t>(rowSize), picture.data.begin() + static_cast<ptrdiff_t>((picture.height - 1 - row) * rowSize));
    }
}

}

QStringList NUnityAssetsWriter::GetSuffixes() const
{
    return { QStringLiteral("assets") };
}

void NUnityAssetsWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    constexpr quint32 VERSION = 21; // of the list, as in Unity 2019
    constexpr quint32 WINDOWS = 19;
    constexpr quint32 KIND_TEXTURE = 28;
    constexpr quint32 KIND_TEXT = 49;
    constexpr quint32 TEXTURE_PLACE = 0; // in the list of kinds
    constexpr quint32 TEXT_PLACE = 1;
    constexpr quint64 DATA_ALIGNMENT = 16;
    constexpr quint64 MAX_PICTURE_SIZE = 256 * 1024 * 1024;
    constexpr size_t HEADER_SIZE = 20;
    constexpr size_t LAST_LISTS_SIZE = 3 * sizeof(quint32) + 1; // scripts, other files, other kinds, and a note, which are all empty
    struct NAsset
    {
        quint32 offset = 0;
        quint32 size = 0;
        quint32 kind = 0;
    };
    const QList<NPackItem> files = job.GetFiles();
    std::vector<NAsset> assets(static_cast<size_t>(files.size()));
    const auto makeList = [&assets](quint64 dataStart, quint64 size)
    {
        NByteBuilder list;
        list.AddBytes(QByteArrayLiteral("2019.4.40f1\0"));
        list.AddLe(WINDOWS);
        list.AddU8(1); // the fields of each kind follow
        list.AddLe(quint32{ 2 });
        AddKind(list, KIND_TEXTURE, MakeTextureNodes());
        AddKind(list, KIND_TEXT, MakeTextNodes());
        list.AddLe(static_cast<quint32>(assets.size()));
        list.Pad(FIELD_ALIGNMENT); // the header before it has an even size too
        quint64 id = 1;
        for(const NAsset& asset : assets)
        {
            list.AddLe(id++);
            list.AddLe(asset.offset);
            list.AddLe(asset.size);
            list.AddLe(asset.kind);
        }
        list.AddBytes(QByteArray(LAST_LISTS_SIZE, '\0'));
        NByteBuilder whole;
        whole.AddBe(static_cast<quint32>(list.GetBytes().size()));
        whole.AddBe(NPackField::Fit<quint32>(size));
        whole.AddBe(VERSION);
        whole.AddBe(static_cast<quint32>(dataStart));
        whole.AddLe(quint32{ 0 }); // all numbers in the list start with their lowest byte
        whole.AddBytes(list.GetBytes());
        whole.Pad(DATA_ALIGNMENT);
        const std::vector<quint8> bytes = whole.GetBytes();
        return bytes;
    };
    static_assert(HEADER_SIZE % FIELD_ALIGNMENT == 0);

    const std::vector<quint8> room = makeList(0, 0); // The list keeps this size.
    out.Write(room);
    const quint64 dataStart = out.GetPos();
    const auto align = [&out](quint64 alignment)
    {
        out.Write(QByteArray(static_cast<qsizetype>((alignment - out.GetPos() % alignment) % alignment), '\0'));
    };
    for(size_t index = 0; index < assets.size(); index++)
    {
        const NPackItem& file = files[static_cast<qsizetype>(index)];
        const QString name = file.path.section(QLatin1Char('/'), -1);
        align(ASSET_ALIGNMENT);
        NAsset& asset = assets[index];
        const quint64 start = out.GetPos();
        asset.offset = NPackField::Fit<quint32>(start - dataStart);
        const bool canBePicture = name.endsWith(QLatin1StringView(".png"), Qt::CaseInsensitive) && file.size <= MAX_PICTURE_SIZE;
        const QByteArray png = canBePicture ? input.Read(file) : QByteArray();
        std::optional<NPixels> picture = canBePicture ? NPngImage::Read(png) : std::nullopt;
        if(picture)
        {
            asset.kind = TEXTURE_PLACE;
            TurnOver(*picture);
            out.Write(MakeTextureStart(name.section(QLatin1Char('.'), 0, -2).toUtf8(), *picture).GetBytes());
            out.Write(picture->data);
            align(FIELD_ALIGNMENT);
            NByteBuilder stream; // the pixels are not in another file
            stream.AddLe(quint64{ 0 });
            AddString(stream, {});
            out.Write(stream.GetBytes());
        }
        else
        {
            asset.kind = TEXT_PLACE;
            NByteBuilder textStart;
            AddString(textStart, name.toUtf8());
            textStart.AddLe(NPackField::Fit<quint32>(file.size));
            out.Write(textStart.GetBytes());
            if(canBePicture)
            {
                out.Write(png);
            }
            else
            {
                input.Copy(file, out);
            }
            align(FIELD_ALIGNMENT);
        }
        asset.size = NPackField::Fit<quint32>(out.GetPos() - start);
    }
    out.WriteAt(0, makeList(dataStart, out.GetPos()));
}

}
