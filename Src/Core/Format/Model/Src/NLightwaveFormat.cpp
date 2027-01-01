#include "NLightwaveFormat.h"

#include "NByteParser.h"
#include "NDocumentFiles.h"
#include "NModelFiles.h"
#include "NNameDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 ID_SIZE = 4;
constexpr quint64 HEAD_SIZE = 12;

struct NChunk
{
    QByteArray id;
    QByteArray data;
};

// sizeSize: chunks inside of others have a size of two bytes
[[nodiscard]] std::vector<NChunk> ReadChunks(NByteParser& parser, quint64 sizeSize)
{
    std::vector<NChunk> chunks;
    while(parser.GetLeft() >= ID_SIZE + sizeSize)
    {
        NChunk chunk;
        chunk.id = parser.ReadBytes(ID_SIZE);
        const quint64 size = sizeSize == sizeof(quint16) ? parser.ReadBe16() : parser.ReadBe32();
        chunk.data = parser.ReadBytes(std::min(size, parser.GetLeft()));
        parser.Skip(std::min(size % 2, parser.GetLeft()));
        chunks.push_back(std::move(chunk));
    }
    return chunks;
}

[[nodiscard]] float ReadFloat(NByteParser& parser)
{
    return std::bit_cast<float>(parser.ReadBe32());
}

// Texts end with a zero byte, and always take an even number of bytes.
[[nodiscard]] QByteArray ReadText(NByteParser& parser)
{
    const QByteArray text = parser.ReadCString();
    parser.Skip(std::min<quint64>((static_cast<quint64>(text.size()) + 1) % 2, parser.GetLeft()));
    return text;
}

[[nodiscard]] quint32 ReadIndex(NByteParser& parser)
{
    constexpr quint32 LARGE = 0xFF00; // marks an index of four bytes
    constexpr quint32 HIGH_MASK = 0xFF;
    const quint32 first = parser.ReadBe16();
    return first < LARGE ? first : (first & HIGH_MASK) << 16 | parser.ReadBe16();
}

[[nodiscard]] QString GetFileName(const QByteArray& path)
{
    const QString name = NNameDecoder::Decode(path).replace(QLatin1Char('\\'), QLatin1Char('/')).replace(QLatin1Char(':'), QLatin1Char('/')).section(QLatin1Char('/'), -1);
    return name;
}

// Where the points are in a texture. A face can have other places than its neighbors.
struct NCoordMap
{
    QByteArray name;
    QHash<quint32, quint32> points;                      // point -> number in the list of the mesh
    QHash<std::pair<quint32, quint32>, quint32> corners; // face and point -> number
};

struct NLayer
{
    quint32 number = 0;
    QString name;
    NModelMesh mesh;
    std::vector<NCoordMap> maps;
    std::vector<quint32> tags; // of each face
};

// A thing in a scene of Modo: a mesh, a part of its place, or a part of a material
struct NItem
{
    struct NLink
    {
        QByteArray graph;
        qint32 item = 0;
        quint32 order = 0; // among the things that link to the same item
    };

    QByteArray kind;
    QString name;
    qint32 number = 0;
    std::optional<quint32> layer;
    std::vector<NLink> links;
    QHash<QByteArray, QByteArray> texts;
    QHash<QByteArray, std::array<double, 3>> vectors;
    QHash<QByteArray, double> numbers;

    [[nodiscard]] const NLink* Find(const QByteArray& graph) const
    {
        const auto found = std::ranges::find(this->links, graph, &NLink::graph);
        return found == this->links.end() ? nullptr : &*found;
    }
};

class NLightwaveReader final
{
public:
    explicit NLightwaveReader(const NFileReaderPtr& file)
        : file(file)
    {
    }

    [[nodiscard]] NArchiveReaderPtr Read()
    {
        NByteParser parser(NDocumentFiles::Read(*this->file));
        parser.Skip(ID_SIZE * 2);
        const QByteArray kind = parser.ReadBytes(ID_SIZE);
        this->isOld = kind == "LWOB";
        this->isModo = kind == "LXOB";
        const std::vector<NChunk> chunks = ReadChunks(parser, sizeof(quint32));
        // Surfaces come last, and faces need them.
        for(const NChunk& chunk : chunks)
        {
            ReadNames(chunk);
        }
        for(const NChunk& chunk : chunks)
        {
            if(chunk.id == "SURF")
            {
                ReadSurface(chunk.data);
            }
            else if(chunk.id == "ITEM")
            {
                ReadItem(chunk.data);
            }
        }
        if(this->isModo)
        {
            AddTagMaterials();
        }
        for(const NChunk& chunk : chunks)
        {
            ReadShape(chunk);
        }
        for(NLayer& layer : this->layers)
        {
            AddLayer(layer);
        }
        this->files.Finish();
        return std::move(this->reader);
    }

private:
    void ReadNames(const NChunk& chunk)
    {
        NByteParser parser(chunk.data);
        if(chunk.id == "TAGS" || chunk.id == "SRFS")
        {
            while(parser.GetLeft() > 0)
            {
                this->tags.push_back(ReadText(parser));
            }
        }
        else if(chunk.id == "CHNM")
        {
            static_cast<void>(parser.ReadBe32());
            while(parser.GetLeft() > 0)
            {
                this->channels.push_back(ReadText(parser));
            }
        }
        else if(chunk.id == "CLIP")
        {
            const quint32 number = parser.ReadBe32();
            for(const NChunk& part : ReadChunks(parser, sizeof(quint16)))
            {
                if(part.id == "STIL")
                {
                    NByteParser name(part.data);
                    this->pictures.insert(number, GetFileName(name.ReadCString()));
                }
            }
        }
    }

    void ReadSurface(const QByteArray& data)
    {
        NByteParser parser(data);
        const QByteArray name = ReadText(parser);
        if(!this->isOld)
        {
            static_cast<void>(ReadText(parser)); // the surface that this one is based on
        }
        NModelMaterial material;
        material.name = NNameDecoder::Decode(name);
        QByteArray coords;
        QByteArray lastTexture;
        for(const NChunk& part : ReadChunks(parser, sizeof(quint16)))
        {
            NByteParser values(part.data);
            if(part.id == "COLR" && this->isOld)
            {
                constexpr double WHITE = 255;
                material.color = { values.ReadU8() / WHITE, values.ReadU8() / WHITE, values.ReadU8() / WHITE };
            }
            else if(part.id == "COLR")
            {
                material.color = { ReadFloat(values), ReadFloat(values), ReadFloat(values) };
            }
            else if(part.id == "VTRN" || (part.id == "TRAN" && !this->isOld))
            {
                material.alpha = 1 - ReadFloat(values);
            }
            else if(this->isOld && part.id.endsWith("TEX"))
            {
                lastTexture = part.id;
            }
            else if(part.id == "TIMG" && lastTexture == "CTEX")
            {
                material.texture = GetFileName(values.ReadCString());
            }
            else if(part.id == "BLOK" && material.texture.isEmpty())
            {
                ReadTexture(values, material, coords);
            }
        }
        this->coordNames.push_back(coords);
        this->surfaces.insert(name, this->files.AddMaterial(std::move(material)));
    }

    // One layer of a texture. Only the ones for the color count.
    void ReadTexture(NByteParser& parser, NModelMaterial& material, QByteArray& coords) const
    {
        QByteArray channel;
        QString picture;
        QByteArray name;
        for(const NChunk& part : ReadChunks(parser, sizeof(quint16)))
        {
            NByteParser values(part.data);
            if(part.id == "IMAP")
            {
                static_cast<void>(ReadText(values)); // the order
                for(const NChunk& setting : ReadChunks(values, sizeof(quint16)))
                {
                    channel = setting.id == "CHAN" ? setting.data : channel;
                }
            }
            else if(part.id == "IMAG")
            {
                picture = this->pictures.value(ReadIndex(values));
            }
            else if(part.id == "VMAP")
            {
                name = ReadText(values);
            }
        }
        if(channel == "COLR" && !picture.isEmpty())
        {
            material.texture = picture;
            coords = name;
        }
    }

    void ReadItem(const QByteArray& data)
    {
        constexpr quint16 IS_FLOAT = 2;
        NByteParser parser(data);
        NItem item;
        item.kind = ReadText(parser);
        item.name = NNameDecoder::Decode(ReadText(parser));
        item.number = static_cast<qint32>(parser.ReadBe32());
        for(const NChunk& part : ReadChunks(parser, sizeof(quint16)))
        {
            NByteParser values(part.data);
            if(part.id == "LAYR")
            {
                item.layer = values.ReadBe32();
            }
            else if(part.id == "LINK")
            {
                const QByteArray graph = ReadText(values);
                const qint32 target = static_cast<qint32>(values.ReadBe32());
                item.links.push_back({ graph, target, values.ReadBe32() });
            }
            else if(part.id == "CHNS")
            {
                const QByteArray name = ReadText(values);
                item.texts.insert(name, ReadText(values));
            }
            else if(part.id == "CHAN")
            {
                const quint16 name = values.ReadBe16();
                if(values.ReadBe16() == IS_FLOAT && name < this->channels.size())
                {
                    item.numbers.insert(this->channels[name], ReadFloat(values));
                }
            }
            else if(part.id == "CHNV")
            {
                const QByteArray name = ReadText(values);
                const quint16 type = values.ReadBe16();
                std::array<double, 3> numbers{};
                if(type == IS_FLOAT && values.ReadBe16() == numbers.size())
                {
                    for(double& number : numbers)
                    {
                        static_cast<void>(ReadText(values)); // X, Y, or Z
                        number = ReadFloat(values);
                    }
                    item.vectors.insert(name, numbers);
                }
            }
        }
        this->items.push_back(std::move(item));
    }

    // Faces have tags with a name. A mask puts the materials below it on the faces with one tag, the others count for everything.
    void AddTagMaterials()
    {
        QHash<qint32, QByteArray> masks;
        for(const NItem& item : this->items)
        {
            if(item.kind == "mask")
            {
                masks.insert(item.number, item.texts.value("ptag"));
            }
        }
        QHash<QByteArray, QString> images; // of each tag
        for(const NItem& item : this->items)
        {
            const NItem::NLink* const parent = item.Find("parent");
            if(item.kind == "imageMap" && parent != nullptr && item.texts.value("effect") == "diffColor")
            {
                images.insert(masks.value(parent->item), FindPicture(item));
            }
        }
        QHash<QByteArray, std::array<double, 3>> colors;
        QHash<QByteArray, double> alphas;
        for(const NItem& item : this->items)
        {
            const NItem::NLink* const parent = item.Find("parent");
            if(item.kind == "advancedMaterial" && parent != nullptr && item.vectors.contains("diffCol"))
            {
                colors.insert(masks.value(parent->item), item.vectors.value("diffCol"));
                alphas.insert(masks.value(parent->item), 1 - item.numbers.value("tranAmt"));
            }
        }
        for(const QByteArray& tag : this->tags)
        {
            if(!this->surfaces.contains(tag))
            {
                NModelMaterial material;
                material.name = NNameDecoder::Decode(tag);
                const auto color = colors.constFind(colors.contains(tag) ? tag : QByteArray());
                if(color != colors.constEnd())
                {
                    material.color = *color;
                    material.alpha = alphas.value(color.key());
                }
                material.texture = images.value(tag);
                this->coordNames.emplace_back();
                this->surfaces.insert(tag, this->files.AddMaterial(std::move(material)));
            }
        }
    }

    // The file of a texture, which is one of the things that it links to
    [[nodiscard]] QString FindPicture(const NItem& texture) const
    {
        QString name;
        for(const NItem::NLink& link : texture.links)
        {
            const auto target = std::ranges::find(this->items, link.item, &NItem::number);
            if(link.graph == "shadeLoc" && target != this->items.end() && target->kind == "videoStill")
            {
                name = GetFileName(target->texts.value("filename"));
            }
        }
        return name;
    }

    [[nodiscard]] NModelPlace GetStep(const NItem& item) const
    {
        NModelPlace step;
        if(item.kind == "translation" && item.vectors.contains("pos"))
        {
            const std::array<double, 3> pos = item.vectors.value("pos");
            step = NModelPlace::Move(pos[0], pos[1], pos[2]);
        }
        else if(item.kind == "scale" && item.vectors.contains("scl"))
        {
            const std::array<double, 3> scale = item.vectors.value("scl");
            step = NModelPlace::Scale(scale[0], scale[1], scale[2]);
        }
        else if(item.kind == "rotation" && item.vectors.contains("rot"))
        {
            constexpr double DEGREES = 180 / std::numbers::pi;
            const std::array<double, 3> angles = item.vectors.value("rot");
            for(const char letter : item.texts.value("order", "zxy"))
            {
                const int axis = letter - 'x';
                if(axis >= 0 && axis < static_cast<int>(angles.size()))
                {
                    step = NModelPlace::TurnAxis(axis, angles[static_cast<size_t>(axis)] * DEGREES) * step;
                }
            }
        }
        return step;
    }

    // The place of the item that holds a mesh, and of the ones above it
    [[nodiscard]] NModelPlace GetItemPlace(quint32 layer) const
    {
        NModelPlace place;
        auto item = std::ranges::find_if(this->items, [layer](const NItem& candidate)
                                         {
                                             return candidate.kind == "mesh" && candidate.layer == layer;
                                         });
        constexpr int MAX_DEPTH = 64;
        for(int depth = 0; depth < MAX_DEPTH && item != this->items.end(); depth++)
        {
            std::vector<std::pair<quint32, const NItem*>> steps;
            for(const NItem& part : this->items)
            {
                for(const NItem::NLink& link : part.links)
                {
                    if(link.graph == "xfrmCore" && link.item == item->number)
                    {
                        steps.push_back({ link.order, &part });
                    }
                }
            }
            std::ranges::stable_sort(steps, {}, &std::pair<quint32, const NItem*>::first);
            for(const std::pair<quint32, const NItem*>& step : steps)
            {
                place = GetStep(*step.second) * place;
            }
            const NItem::NLink* const parent = item->Find("parent");
            item = parent == nullptr ? this->items.end() : std::ranges::find(this->items, parent->item, &NItem::number);
        }
        return place;
    }

    [[nodiscard]] NLayer& GetLayer()
    {
        if(this->layers.empty())
        {
            this->layers.emplace_back();
        }
        return this->layers.back();
    }

    void ReadShape(const NChunk& chunk)
    {
        NByteParser parser(chunk.data);
        if(chunk.id == "LAYR")
        {
            constexpr quint64 PIVOT_SIZE = sizeof(float) * 3;
            NLayer layer;
            layer.number = parser.ReadBe16();
            parser.Skip(sizeof(quint16) + PIVOT_SIZE);
            layer.name = NNameDecoder::Decode(ReadText(parser));
            this->layers.push_back(std::move(layer));
        }
        else if(chunk.id == "PNTS")
        {
            NLayer& layer = GetLayer();
            this->pointStart = static_cast<quint32>(layer.mesh.points.size());
            while(parser.GetLeft() >= sizeof(float) * 3)
            {
                layer.mesh.points.push_back({ ReadFloat(parser), ReadFloat(parser), ReadFloat(parser) });
            }
        }
        else if(chunk.id == "POLS")
        {
            this->faceStart = static_cast<quint32>(GetLayer().mesh.faces.size());
            ReadFaces(parser);
        }
        else if(chunk.id == "PTAG" && parser.ReadBytes(ID_SIZE) == (this->isModo ? "MATR" : "SURF"))
        {
            NLayer& layer = GetLayer();
            while(parser.GetLeft() >= sizeof(quint16) * 2)
            {
                const quint32 face = ReadIndex(parser) + this->faceStart;
                const quint16 tag = parser.ReadBe16();
                if(face < layer.tags.size())
                {
                    layer.tags[face] = tag;
                }
            }
        }
        else if(chunk.id == "VMAP" || chunk.id == "VMAD")
        {
            ReadCoords(parser, chunk.id == "VMAD");
        }
    }

    void ReadFaces(NByteParser& parser)
    {
        constexpr quint16 COUNT_MASK = 0x3FF;
        NLayer& layer = GetLayer();
        const QByteArray kind = this->isOld ? QByteArray("FACE") : parser.ReadBytes(ID_SIZE);
        if(kind != "FACE" && kind != "PTCH" && kind != "SUBD")
        {
            return;
        }
        while(parser.GetLeft() >= sizeof(quint16))
        {
            const quint16 count = this->isOld ? parser.ReadBe16() : parser.ReadBe16() & COUNT_MASK;
            for(quint16 corner = 0; corner < count; corner++)
            {
                const quint32 point = (this->isOld ? parser.ReadBe16() : ReadIndex(parser)) + this->pointStart;
                layer.mesh.corners.push_back({ point });
            }
            quint32 tag = 0;
            if(this->isOld)
            {
                const int surface = static_cast<qint16>(parser.ReadBe16());
                tag = static_cast<quint32>(std::max(std::abs(surface) - 1, 0));
                if(surface < 0) // smaller faces lie on this one
                {
                    static_cast<void>(parser.ReadBe16());
                }
            }
            if(count > 0)
            {
                layer.mesh.EndFace();
                layer.tags.push_back(tag);
            }
        }
    }

    // forFaces: the values are only for the corner of one face
    void ReadCoords(NByteParser& parser, bool forFaces)
    {
        constexpr quint64 COORD_SIZE = sizeof(float) * 2;
        const QByteArray kind = parser.ReadBytes(ID_SIZE);
        const quint16 size = parser.ReadBe16();
        const QByteArray name = ReadText(parser);
        if(kind != "TXUV" || size != 2)
        {
            return;
        }
        NLayer& layer = GetLayer();
        auto map = std::ranges::find(layer.maps, name, &NCoordMap::name);
        if(map == layer.maps.end())
        {
            layer.maps.push_back({ name, {}, {} });
            map = layer.maps.end() - 1;
        }
        while(parser.GetLeft() >= COORD_SIZE + sizeof(quint16))
        {
            const quint32 point = ReadIndex(parser) + this->pointStart;
            const quint32 number = static_cast<quint32>(layer.mesh.coords.size());
            if(forFaces)
            {
                map->corners.insert({ ReadIndex(parser) + this->faceStart, point }, number);
            }
            else
            {
                map->points.insert(point, number);
            }
            layer.mesh.coords.push_back({ ReadFloat(parser), ReadFloat(parser) });
        }
    }

    void AddLayer(NLayer& layer)
    {
        size_t corner = 0;
        for(size_t face = 0; face < layer.mesh.faces.size(); face++)
        {
            NModelMesh::NFace& current = layer.mesh.faces[face];
            const quint32 tag = layer.tags[face];
            current.material = this->surfaces.value(tag < this->tags.size() ? this->tags[tag] : QByteArray(), -1);
            const QByteArray wanted = current.material >= 0 ? this->coordNames[static_cast<size_t>(current.material)] : QByteArray();
            auto map = std::ranges::find(layer.maps, wanted, &NCoordMap::name);
            map = map == layer.maps.end() ? layer.maps.begin() : map;
            for(; corner < current.end && map != layer.maps.end(); corner++)
            {
                NModelMesh::NCorner& place = layer.mesh.corners[corner];
                const quint32 shared = map->points.value(place.point, NModelMesh::NONE);
                place.coord = map->corners.value({ static_cast<quint32>(face), place.point }, shared);
            }
            corner = current.end;
        }
        // LightWave counts the depth in the other direction.
        const NModelPlace place = this->isModo ? GetItemPlace(layer.number) : NModelPlace::Scale(1, 1, -1);
        this->files.AddMesh(layer.name, std::move(layer.mesh), place);
    }

    NFileReaderPtr file;
    bool isOld = false;
    bool isModo = false;
    std::unique_ptr<NPackedReader> reader = std::make_unique<NPackedReader>();
    NModelFiles files{ *this->reader };
    std::vector<QByteArray> tags;
    std::vector<QByteArray> channels; // the names of numbers in items of Modo
    QHash<quint32, QString> pictures;
    QHash<QByteArray, int> surfaces;
    std::vector<QByteArray> coordNames; // of each surface
    std::vector<NItem> items;
    std::vector<NLayer> layers;
    quint32 pointStart = 0;
    quint32 faceStart = 0;
};

}

QStringList NLightwaveFormat::GetSuffixes() const
{
    return { QStringLiteral("lwo"), QStringLiteral("lxo") };
}

bool NLightwaveFormat::IsMatch(const NFileReader& file) const
{
    const QByteArray head = file.Peek(0, HEAD_SIZE);
    const bool isMatch = head.startsWith("FORM") && (head.endsWith("LWOB") || head.endsWith("LWO2") || head.endsWith("LXOB"));
    return isMatch;
}

NArchiveReaderPtr NLightwaveFormat::Open(const NFileReaderPtr& file) const
{
    NArchiveReaderPtr reader = NLightwaveReader(file).Read();
    return reader;
}

}
