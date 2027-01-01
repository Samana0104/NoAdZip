#include "NHalfLifeModelBuilder.h"

#include "NArchiveError.h"
#include "NByteBuilder.h"
#include "NColorTable.h"
#include "NModelNames.h"
#include "NModelSkin.h"
#include "NPackField.h"

namespace NoAdZip
{

namespace
{

constexpr size_t CORNERS = 3;
constexpr qsizetype NAME_SIZE = 64;
constexpr qsizetype SHORT_NAME_SIZE = 32;
constexpr size_t ALIGNMENT = 4;

using NVector = std::array<float, 3>;

struct NBounds
{
    NVector least{};
    NVector most{};
};

[[nodiscard]] NBounds FindBounds(const std::vector<std::pair<QString, NModelInput::NPart>>& parts)
{
    NBounds bounds{ parts.front().second.points.front(), parts.front().second.points.front() };
    for(const auto& [name, part] : parts)
    {
        for(const NVector& point : part.points)
        {
            for(size_t axis = 0; axis < point.size(); axis++)
            {
                bounds.least[axis] = std::min(bounds.least[axis], point[axis]);
                bounds.most[axis] = std::max(bounds.most[axis], point[axis]);
            }
        }
    }
    return bounds;
}

void AddZeros(NByteBuilder& data, size_t count)
{
    data.AddBytes(QByteArray(static_cast<qsizetype>(count), '\0'));
}

// The lists of the file, and where they start
class NFileBuilder final
{
public:
    explicit NFileBuilder(const NModelInput& model)
        : model(model)
        , parts(model.MakeAllParts())
        , bounds(FindBounds(this->parts))
    {
        for(auto& [name, part] : this->parts)
        {
            part.MakeNormals();
        }
    }

    [[nodiscard]] std::vector<quint8> Make()
    {
        AddZeros(this->data, HEADER_SIZE); // comes at the end
        const quint32 bones = AddBone();
        const quint32 boxes = AddBox();
        const quint32 movements = AddMovement();
        const quint32 movementGroups = AddMovementGroup();
        const quint32 bodyParts = AddBody();
        const std::vector<NModelInput::NMaterial> materials = this->model.GetAllMaterials();
        const quint32 textureCount = static_cast<quint32>(materials.size());
        const quint32 textures = AddTextures(materials);

        constexpr quint32 VERSION = 10;
        NByteBuilder header;
        header.AddBytes(QByteArrayLiteral("IDST"));
        header.AddLe(VERSION);
        header.AddBytes(NPackField::Pad(QByteArrayLiteral("model.mdl"), NAME_SIZE));
        header.AddLe(NPackField::Fit<quint32>(this->data.GetBytes().size()));
        AddZeros(header, sizeof(NVector)); // eyes
        AddBounds(header);                 // for walking
        AddBounds(header);                 // for drawing
        header.AddLe(quint32{ 0 });        // flags
        // Each pair is a count and a place. Controllers, attachments, sounds, and changes between movements are not there.
        const quint32 end = static_cast<quint32>(this->data.GetBytes().size());
        for(const quint32 number : { 1U, bones, 0U, end, 1U, boxes, 1U, movements, 1U, movementGroups })
        {
            header.AddLe(number);
        }
        for(const quint32 number : { textureCount, textures, this->pixelStart, textureCount, 1U, this->skinStart, 1U, bodyParts, 0U, end, 0U, 0U, 0U, 0U, 0U, end })
        {
            header.AddLe(number);
        }
        std::vector<quint8> file = this->data.GetBytes();
        std::ranges::copy(header.GetBytes(), file.begin());
        return file;
    }

private:
    static constexpr size_t HEADER_SIZE = 244;

    [[nodiscard]] quint32 GetPos()
    {
        this->data.Pad(ALIGNMENT);
        return NPackField::Fit<quint32>(this->data.GetBytes().size());
    }

    void AddBounds(NByteBuilder& out) const
    {
        out.AddFloats(this->bounds.least);
        out.AddFloats(this->bounds.most);
    }

    [[nodiscard]] quint32 AddBone()
    {
        constexpr quint32 NONE = 0xFFFFFFFF;
        constexpr size_t AXES = 6; // place and direction
        const quint32 start = GetPos();
        this->data.AddBytes(NPackField::Pad(QByteArrayLiteral("root"), SHORT_NAME_SIZE));
        this->data.AddLe(NONE);         // no parent
        this->data.AddLe(quint32{ 0 }); // flags
        for(size_t axis = 0; axis < AXES; axis++)
        {
            this->data.AddLe(NONE); // controllers
        }
        AddZeros(this->data, AXES * sizeof(float));
        this->data.AddFloats(std::array{ 1.0F, 1.0F, 1.0F, 1.0F, 1.0F, 1.0F }); // steps of the movements
        return start;
    }

    [[nodiscard]] quint32 AddBox()
    {
        const quint32 start = GetPos();
        this->data.AddLe(quint32{ 0 }); // the bone
        this->data.AddLe(quint32{ 0 }); // the group
        AddBounds(this->data);
        return start;
    }

    [[nodiscard]] quint32 AddMovement()
    {
        constexpr float FRAMES_PER_SECOND = 30;
        constexpr size_t AXES = 6;
        const quint32 steps = GetPos();
        AddZeros(this->data, AXES * sizeof(quint16)); // The bone never moves.
        const quint32 start = GetPos();
        this->data.AddBytes(NPackField::Pad(QByteArrayLiteral("idle"), SHORT_NAME_SIZE));
        this->data.AddFloats(std::array{ FRAMES_PER_SECOND });
        AddZeros(this->data, sizeof(quint32) * 5); // flags, what it is for, and events
        this->data.AddLe(quint32{ 1 });            // frames
        AddZeros(this->data, sizeof(quint32) * 9); // how it moves through the world
        AddBounds(this->data);
        this->data.AddLe(quint32{ 1 });
        this->data.AddLe(steps);
        AddZeros(this->data, sizeof(quint32) * 12); // mixing, groups, and what comes next
        return start;
    }

    [[nodiscard]] quint32 AddMovementGroup()
    {
        const quint32 start = GetPos();
        this->data.AddBytes(NPackField::Pad(QByteArrayLiteral("default"), SHORT_NAME_SIZE));
        AddZeros(this->data, NAME_SIZE + sizeof(quint32) * 2);
        return start;
    }

    [[nodiscard]] quint32 AddBody()
    {
        size_t pointCount = 0;
        for(const auto& [name, part] : this->parts)
        {
            pointCount += part.points.size();
        }
        static_cast<void>(NPackField::Fit<quint16>(pointCount));
        const quint32 owners = GetPos();
        AddZeros(this->data, pointCount); // the bone of each point
        const quint32 points = GetPos();
        for(const auto& [name, part] : this->parts)
        {
            for(const NVector& point : part.points)
            {
                this->data.AddFloats(point);
            }
        }
        const quint32 normals = GetPos();
        for(const auto& [name, part] : this->parts)
        {
            for(const NVector& normal : part.normals)
            {
                this->data.AddFloats(normal);
            }
        }
        std::vector<quint32> triangles;
        size_t first = 0;
        for(const auto& [name, part] : this->parts)
        {
            triangles.push_back(GetPos());
            AddTriangles(part, first);
            first += part.points.size();
        }
        const quint32 meshes = GetPos();
        for(size_t number = 0; number < this->parts.size(); number++)
        {
            const NModelInput::NPart& part = this->parts[number].second;
            this->data.AddLe(static_cast<quint32>(part.triangles.size() / CORNERS));
            this->data.AddLe(triangles[number]);
            this->data.AddLe(static_cast<quint32>(this->model.GetMaterialNumber(part.material)));
            this->data.AddLe(static_cast<quint32>(part.normals.size()));
            this->data.AddLe(quint32{ 0 });
        }
        const quint32 models = GetPos();
        const QByteArray title = NModelNames().Add(this->parts.front().first);
        this->data.AddBytes(NPackField::Pad(title.left(NAME_SIZE - 1), NAME_SIZE));
        const quint32 count = static_cast<quint32>(pointCount);
        for(const quint32 number : { 0U, 0U, static_cast<quint32>(this->parts.size()), meshes, count, owners, points, count, owners, normals, 0U, 0U })
        {
            this->data.AddLe(number);
        }
        const quint32 start = GetPos();
        this->data.AddBytes(NPackField::Pad(QByteArrayLiteral("body"), NAME_SIZE));
        for(const quint32 number : { 1U, 1U, models })
        {
            this->data.AddLe(number);
        }
        return start;
    }

    // Each triangle is a row of its own.
    void AddTriangles(const NModelInput::NPart& part, size_t first)
    {
        const NPixels picture = NModelSkin::MakePicture(this->model, this->model.GetAllMaterials()[this->model.GetMaterialNumber(part.material)]);
        NModelMesh shape;
        shape.coords = part.coords;
        for(size_t start = 0; start < part.triangles.size(); start += CORNERS)
        {
            std::array<NModelMesh::NCorner, CORNERS> corners;
            for(size_t corner = 0; corner < CORNERS; corner++)
            {
                const quint32 point = part.triangles[start + corner];
                corners[corner] = { point, point, point };
            }
            const NModelSkin::NPlaces places = NModelSkin::GetCoords(shape, corners);
            this->data.AddLe(static_cast<quint16>(CORNERS));
            // The faces turn the other way than in other programs.
            for(size_t left = CORNERS; left > 0; left--)
            {
                const quint16 point = static_cast<quint16>(first + corners[left - 1].point);
                this->data.AddLe(point);
                this->data.AddLe(point); // the direction
                this->data.AddLe(NPackField::Fit<quint16>(static_cast<quint64>(std::lround(places[left - 1][0] * picture.width))));
                this->data.AddLe(NPackField::Fit<quint16>(static_cast<quint64>(std::lround(places[left - 1][1] * picture.height))));
            }
        }
        this->data.AddLe(quint16{ 0 });
    }

    [[nodiscard]] quint32 AddTextures(const std::vector<NModelInput::NMaterial>& materials)
    {
        constexpr size_t COLOR_COUNT = 256;
        constexpr quint64 ITEM_SIZE = NAME_SIZE + sizeof(quint32) * 4;
        const quint32 start = GetPos();
        this->skinStart = NPackField::Fit<quint32>(start + materials.size() * ITEM_SIZE);
        NByteBuilder numbers;
        for(size_t number = 0; number < materials.size(); number++)
        {
            numbers.AddLe(NPackField::Fit<quint16>(number));
        }
        numbers.Pad(ALIGNMENT);
        this->pixelStart = NPackField::Fit<quint32>(quint64{ this->skinStart } + numbers.GetBytes().size());
        NByteBuilder pixels;
        NModelNames names;
        for(const NModelInput::NMaterial& material : materials)
        {
            const NPixels picture = NModelSkin::MakePicture(this->model, material);
            const QByteArray name = names.Add(material.name).left(NAME_SIZE - 5) + ".bmp";
            this->data.AddBytes(NPackField::Pad(name, NAME_SIZE));
            this->data.AddLe(quint32{ 0 }); // flags
            this->data.AddLe(picture.width);
            this->data.AddLe(picture.height);
            this->data.AddLe(NPackField::Fit<quint32>(this->pixelStart + pixels.GetBytes().size()));
            NColorTable colors = NColorTable::Choose(picture.data, COLOR_COUNT);
            for(size_t pixel = 0; pixel < picture.data.size(); pixel += NPngImage::PIXEL_SIZE)
            {
                pixels.AddU8(colors.Find({ picture.data[pixel], picture.data[pixel + 1], picture.data[pixel + 2] }));
            }
            for(const NColorTable::NColor& color : colors.GetColors())
            {
                pixels.AddBytes(color);
            }
            AddZeros(pixels, (COLOR_COUNT - colors.GetColors().size()) * NColorTable::NColor().size());
            pixels.Pad(ALIGNMENT);
        }
        this->data.AddBytes(numbers.GetBytes());
        this->data.AddBytes(pixels.GetBytes());
        return start;
    }

    const NModelInput& model;
    std::vector<std::pair<QString, NModelInput::NPart>> parts;
    NBounds bounds;
    NByteBuilder data;
    quint32 skinStart = 0;
    quint32 pixelStart = 0;
};

}

std::vector<quint8> NHalfLifeModelBuilder::Make(const NModelInput& model)
{
    std::vector<quint8> file = NFileBuilder(model).Make();
    return file;
}

}
