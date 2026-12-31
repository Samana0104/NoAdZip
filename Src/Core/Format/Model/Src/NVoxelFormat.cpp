#include "NVoxelFormat.h"

#include "NByteParser.h"
#include "NDocumentFiles.h"
#include "NGamePack.h"
#include "NModelFiles.h"

namespace NoAdZip
{

namespace
{

constexpr QByteArrayView MAGIC("VOX ");
constexpr quint64 HEAD_SIZE = 8;
constexpr size_t COLOR_COUNT = 256;
constexpr size_t SIDE = 256; // places are stored in one byte

using NPlaceIndex = std::array<int, 3>;
using NTexts = QHash<QByteArray, QByteArray>;

struct NVoxelModel
{
    NPlaceIndex size{};
    NExtent cubes; // four bytes for each: the place and the color
};

// A part of the scene: something that moves its child, a group, or models
struct NVoxelNode
{
    QByteArray name;
    NModelPlace place;
    std::vector<quint32> children;
    std::vector<quint32> models;
};

[[nodiscard]] QByteArray ReadText(NByteParser& parser)
{
    const quint32 size = parser.ReadLe32();
    const QByteArray text = parser.ReadBytes(size);
    return text;
}

[[nodiscard]] NTexts ReadTexts(NByteParser& parser)
{
    const quint32 count = parser.ReadLe32();
    NTexts texts;
    for(quint32 number = 0; number < count; number++)
    {
        const QByteArray key = ReadText(parser);
        texts.insert(key, ReadText(parser));
    }
    return texts;
}

// One byte says which axis each row takes and which rows are negative.
[[nodiscard]] NModelPlace ReadPlace(const NTexts& texts)
{
    constexpr int AXIS_MASK = 3;
    constexpr int SIGN_BIT = 4;
    constexpr size_t ROW = 4;
    constexpr size_t MOVE = 12;
    NModelPlace place;
    if(texts.contains("_r"))
    {
        const int bits = texts.value("_r").toInt();
        const int first = bits & AXIS_MASK;
        const int second = (bits >> 2) & AXIS_MASK;
        const std::array<int, 3> axes{ first, second, 3 - first - second };
        if(first < 3 && second < 3 && first != second)
        {
            for(size_t row = 0; row < axes.size(); row++)
            {
                for(size_t axis = 0; axis < axes.size(); axis++)
                {
                    const double sign = (bits & (1 << (SIGN_BIT + static_cast<int>(row)))) != 0 ? -1 : 1;
                    place.cells[axis * ROW + row] = axes[row] == static_cast<int>(axis) ? sign : 0;
                }
            }
        }
    }
    const QList<QByteArray> move = texts.value("_t").split(' ');
    for(qsizetype axis = 0; axis < 3 && move.size() == 3; axis++)
    {
        place.cells[MOVE + static_cast<size_t>(axis)] = move[axis].toInt();
    }
    return place;
}

// The colors of files that do not have their own
[[nodiscard]] std::array<quint32, COLOR_COUNT> MakeColors()
{
    constexpr std::array<quint32, 6> STEPS{ 0xFF, 0xCC, 0x99, 0x66, 0x33, 0x00 };
    constexpr std::array<quint32, 10> SHADES{ 0xEE, 0xDD, 0xBB, 0xAA, 0x88, 0x77, 0x55, 0x44, 0x22, 0x11 };
    constexpr std::array<quint32, 4> CHANNELS{ 0x000001, 0x000100, 0x010000, 0x010101 };
    std::array<quint32, COLOR_COUNT> colors{};
    size_t number = 0;
    for(const quint32 red : STEPS)
    {
        for(const quint32 green : STEPS)
        {
            for(const quint32 blue : STEPS)
            {
                colors[number] = red | green << 8 | blue << 16;
                number++;
            }
        }
    }
    number--; // black is not in the list
    for(const quint32 channel : CHANNELS)
    {
        for(const quint32 shade : SHADES)
        {
            colors[number] = shade * channel;
            number++;
        }
    }
    return colors;
}

[[nodiscard]] size_t GetCell(size_t x, size_t y, size_t z)
{
    return (z * SIDE + y) * SIDE + x;
}

// Makes the sides that can be seen. The middle of the model is at zero.
[[nodiscard]] NModelMeshPtr LoadMesh(const NFileReader& file, const NVoxelModel& model, const std::array<int, COLOR_COUNT>& materials)
{
    struct NSide
    {
        std::array<int, 3> step;
        std::array<std::array<int, 3>, 4> corners;
    };
    static constexpr std::array<NSide, 6> SIDES{ {
        { { -1, 0, 0 }, { { { 0, 0, 0 }, { 0, 0, 1 }, { 0, 1, 1 }, { 0, 1, 0 } } } },
        { { 1, 0, 0 }, { { { 1, 0, 0 }, { 1, 1, 0 }, { 1, 1, 1 }, { 1, 0, 1 } } } },
        { { 0, -1, 0 }, { { { 0, 0, 0 }, { 1, 0, 0 }, { 1, 0, 1 }, { 0, 0, 1 } } } },
        { { 0, 1, 0 }, { { { 0, 1, 0 }, { 0, 1, 1 }, { 1, 1, 1 }, { 1, 1, 0 } } } },
        { { 0, 0, -1 }, { { { 0, 0, 0 }, { 0, 1, 0 }, { 1, 1, 0 }, { 1, 0, 0 } } } },
        { { 0, 0, 1 }, { { { 0, 0, 1 }, { 1, 0, 1 }, { 1, 1, 1 }, { 0, 1, 1 } } } },
    } };
    std::vector<quint8> cells(SIDE * SIDE * SIDE);
    NByteParser parser(file.ReadBlock(model.cubes.offset, model.cubes.size));
    while(parser.GetLeft() >= sizeof(quint32))
    {
        const size_t x = parser.ReadU8();
        const size_t y = parser.ReadU8();
        const size_t z = parser.ReadU8();
        cells[GetCell(x, y, z)] = parser.ReadU8();
    }
    auto mesh = std::make_shared<NModelMesh>();
    QHash<quint32, quint32> points;
    for(size_t cell = 0; cell < cells.size(); cell++)
    {
        if(cells[cell] == 0)
        {
            continue;
        }
        const std::array<int, 3> place{ static_cast<int>(cell % SIDE), static_cast<int>(cell / SIDE % SIDE), static_cast<int>(cell / SIDE / SIDE) };
        for(const NSide& side : SIDES)
        {
            std::array<int, 3> neighbor{};
            bool isInside = true;
            for(size_t axis = 0; axis < place.size(); axis++)
            {
                neighbor[axis] = place[axis] + side.step[axis];
                isInside = isInside && neighbor[axis] >= 0 && neighbor[axis] < static_cast<int>(SIDE);
            }
            if(isInside && cells[GetCell(static_cast<size_t>(neighbor[0]), static_cast<size_t>(neighbor[1]), static_cast<size_t>(neighbor[2]))] != 0)
            {
                continue;
            }
            for(const std::array<int, 3>& corner : side.corners)
            {
                constexpr quint32 KEY_SIDE = SIDE + 1;
                const std::array<int, 3> point{ place[0] + corner[0], place[1] + corner[1], place[2] + corner[2] };
                const quint32 key = (static_cast<quint32>(point[2]) * KEY_SIDE + static_cast<quint32>(point[1])) * KEY_SIDE + static_cast<quint32>(point[0]);
                auto known = points.constFind(key);
                if(known == points.cend())
                {
                    known = points.insert(key, static_cast<quint32>(mesh->points.size()));
                    std::array<float, 3> middle{};
                    for(size_t axis = 0; axis < point.size(); axis++)
                    {
                        middle[axis] = static_cast<float>(point[axis] - model.size[axis] / 2);
                    }
                    mesh->points.push_back(middle);
                }
                mesh->corners.push_back({ *known });
            }
            mesh->EndFace(materials[cells[cell]]);
        }
    }
    return mesh;
}

class NVoxelReader final
{
public:
    explicit NVoxelReader(const NFileReaderPtr& file)
        : file(file)
    {
    }

    [[nodiscard]] NArchiveReaderPtr Read()
    {
        ReadChunks();
        AddColors();
        if(this->nodes.empty())
        {
            for(size_t model = 0; model < this->models.size(); model++)
            {
                AddModel({}, model, {});
            }
        }
        else
        {
            AddNode(0, {}, {}, 0);
        }
        this->files.Finish();
        return std::move(this->reader);
    }

private:
    void ReadChunks()
    {
        constexpr quint64 NAME_SIZE = 4;
        NByteParser parser(NDocumentFiles::Read(*this->file));
        parser.Skip(HEAD_SIZE);
        while(parser.GetLeft() >= NAME_SIZE + sizeof(quint32) * 2)
        {
            const QByteArray name = parser.ReadBytes(NAME_SIZE);
            const quint32 size = parser.ReadLe32();
            parser.Skip(sizeof(quint32)); // the size of the chunks inside, which follow
            const quint64 start = parser.GetPos();
            NByteParser chunk(parser.ReadBytes(size));
            if(name == "SIZE")
            {
                NVoxelModel model;
                for(int& side : model.size)
                {
                    side = static_cast<int>(std::min<quint32>(chunk.ReadLe32(), std::numeric_limits<quint16>::max()));
                }
                this->models.push_back(model);
            }
            else if(name == "XYZI" && !this->models.empty())
            {
                const quint64 cubeSize = quint64{ chunk.ReadLe32() } * sizeof(quint32);
                this->models.back().cubes = { start + sizeof(quint32), std::min(cubeSize, chunk.GetLeft()) };
            }
            else if(name == "RGBA")
            {
                for(quint32& color : this->colors)
                {
                    color = chunk.ReadLe32();
                }
            }
            else if(name == "nTRN" || name == "nGRP" || name == "nSHP")
            {
                ReadNode(name, chunk);
            }
        }
    }

    void ReadNode(const QByteArray& kind, NByteParser& chunk)
    {
        const quint32 number = chunk.ReadLe32();
        NVoxelNode node;
        node.name = ReadTexts(chunk).value("_name");
        if(kind == "nTRN")
        {
            node.children.push_back(chunk.ReadLe32());
            chunk.Skip(sizeof(quint32) * 2); // reserved, and the layer
            if(chunk.ReadLe32() > 0)
            {
                node.place = ReadPlace(ReadTexts(chunk));
            }
        }
        else
        {
            const quint32 count = chunk.ReadLe32();
            NGamePack::CheckCount(count, sizeof(quint32), chunk.GetLeft());
            for(quint32 index = 0; index < count; index++)
            {
                (kind == "nGRP" ? node.children : node.models).push_back(chunk.ReadLe32());
                if(kind == "nSHP")
                {
                    static_cast<void>(ReadTexts(chunk));
                }
            }
        }
        this->nodes.insert(number, std::move(node));
    }

    void AddColors()
    {
        QSet<quint8> used;
        for(const NVoxelModel& model : this->models)
        {
            const QByteArray cubes = this->file->ReadBlock(model.cubes.offset, model.cubes.size);
            for(qsizetype place = sizeof(quint32) - 1; place < cubes.size(); place += sizeof(quint32))
            {
                used.insert(static_cast<quint8>(cubes[place]));
            }
        }
        for(size_t number = 1; number < COLOR_COUNT; number++)
        {
            if(used.contains(static_cast<quint8>(number)))
            {
                constexpr double WHITE = 255;
                constexpr quint32 MASK = 0xFF;
                const quint32 color = this->colors[number - 1];
                NModelMaterial material;
                material.name = QStringLiteral("color-%1").arg(number);
                material.color = { (color & MASK) / WHITE, (color >> 8 & MASK) / WHITE, (color >> 16 & MASK) / WHITE };
                this->materials[number] = this->files.AddMaterial(std::move(material));
            }
        }
    }

    void AddNode(quint32 number, const NModelPlace& place, const QByteArray& name, int depth)
    {
        constexpr int MAX_DEPTH = 100;
        this->nodeCount++;
        // A damaged file can put a group into itself.
        if(depth > MAX_DEPTH || this->nodeCount > NGamePack::MAX_FILES / 10)
        {
            ThrowDamaged();
        }
        const auto found = this->nodes.constFind(number);
        if(found == this->nodes.cend())
        {
            return;
        }
        const NVoxelNode& node = *found;
        const NModelPlace inner = place * node.place;
        const QByteArray innerName = node.name.isEmpty() ? name : node.name;
        for(const quint32 child : node.children)
        {
            AddNode(child, inner, innerName, depth + 1);
        }
        for(const quint32 model : node.models)
        {
            AddModel(innerName, model, inner);
        }
    }

    void AddModel(const QByteArray& name, size_t number, const NModelPlace& place)
    {
        if(number < this->models.size())
        {
            this->files.AddMesh(QString::fromUtf8(name), [file = this->file, model = this->models[number], materials = this->materials]
                                {
                                    NModelMeshPtr mesh = LoadMesh(*file, model, materials);
                                    return mesh;
                                },
                                place);
        }
    }

    NFileReaderPtr file;
    std::unique_ptr<NPackedReader> reader = std::make_unique<NPackedReader>();
    NModelFiles files{ *this->reader };
    std::vector<NVoxelModel> models;
    QHash<quint32, NVoxelNode> nodes;
    std::array<quint32, COLOR_COUNT> colors = MakeColors();
    std::array<int, COLOR_COUNT> materials{};
    quint32 nodeCount = 0;
};

}

QStringList NVoxelFormat::GetSuffixes() const
{
    return { QStringLiteral("vox") };
}

bool NVoxelFormat::IsMatch(const NFileReader& file) const
{
    const QByteArray head = file.Peek(0, HEAD_SIZE + MAGIC.size());
    const bool isMatch = head.startsWith(MAGIC) && head.endsWith("MAIN");
    return isMatch;
}

NArchiveReaderPtr NVoxelFormat::Open(const NFileReaderPtr& file) const
{
    NArchiveReaderPtr reader = NVoxelReader(file).Read();
    return reader;
}

}
