#include "NX3dFormat.h"

#include "NArchiveError.h"
#include "NDocumentFiles.h"
#include "NModelFiles.h"
#include "NModelShapes.h"
#include "NSceneNode.h"
#include "NTokenReader.h"

namespace NoAdZip
{

namespace
{

constexpr size_t AXES = 3;

using NVector = std::array<double, AXES>;

[[nodiscard]] NVector Subtract(const NVector& first, const NVector& second)
{
    return { first[0] - second[0], first[1] - second[1], first[2] - second[2] };
}

[[nodiscard]] NVector Cross(const NVector& first, const NVector& second)
{
    return { first[1] * second[2] - first[2] * second[1], first[2] * second[0] - first[0] * second[2], first[0] * second[1] - first[1] * second[0] };
}

[[nodiscard]] double GetLength(const NVector& vector)
{
    const double length = std::hypot(vector[0], vector[1], vector[2]);
    return length;
}

// An axis and an angle
[[nodiscard]] NModelPlace MakeTurn(const std::array<double, 4>& turn)
{
    NModelPlace place;
    const double length = std::hypot(turn[0], turn[1], turn[2]);
    if(length > 0)
    {
        const double scale = std::sin(turn[3] / 2) / length;
        place = NModelPlace::Turn(turn[0] * scale, turn[1] * scale, turn[2] * scale, std::cos(turn[3] / 2));
    }
    return place;
}

[[nodiscard]] NModelPlace ReadPlace(const NSceneNode& node)
{
    const NVector move = node.GetVector<AXES>("translation", {});
    const NVector center = node.GetVector<AXES>("center", {});
    const NVector scale = node.GetVector<AXES>("scale", { 1, 1, 1 });
    const NModelPlace turn = MakeTurn(node.GetVector<4>("rotation", { 0, 0, 1, 0 }));
    const NModelPlace scaleTurn = MakeTurn(node.GetVector<4>("scaleOrientation", { 0, 0, 1, 0 }));
    const NModelPlace place = NModelPlace::Move(move[0] + center[0], move[1] + center[1], move[2] + center[2]) * turn * scaleTurn *
                              NModelPlace::Scale(scale[0], scale[1], scale[2]) * scaleTurn.Invert() * NModelPlace::Move(-center[0], -center[1], -center[2]);
    return place;
}

template <size_t SIZE>
[[nodiscard]] std::vector<std::array<float, SIZE>> ReadVectors(const NSceneNode* node, const QByteArray& field, size_t step = SIZE)
{
    std::vector<std::array<float, SIZE>> vectors;
    const std::vector<double> numbers = node == nullptr ? std::vector<double>() : node->GetNumbers(field);
    for(size_t start = 0; start + step <= numbers.size(); start += step)
    {
        std::array<float, SIZE> vector{};
        for(size_t part = 0; part < SIZE; part++)
        {
            vector[part] = static_cast<float>(numbers[start + part]);
        }
        vectors.push_back(vector);
    }
    return vectors;
}

// Reads the kinds of geometry that have a list of points.
class NGeometryReader final
{
public:
    explicit NGeometryReader(const NSceneNode& node)
        : node(node)
    {
        this->mesh.points = ReadVectors<AXES>(node.Find({ "Coordinate", "CoordinateDouble" }), "point");
        this->mesh.coords = ReadVectors<2>(node.Find({ "TextureCoordinate" }), "point");
        this->mesh.normals = ReadVectors<AXES>(node.Find({ "Normal" }), "vector");
        this->coordIndices = node.GetNumbers("texCoordIndex");
        this->normalIndices = node.GetNumbers("normalIndex");
        // OBJ files have colors only for the points.
        const NSceneNode* const alphaColor = node.Find({ "ColorRGBA" });
        this->mesh.colors = alphaColor == nullptr ? ReadVectors<AXES>(node.Find({ "Color" }), "color") : ReadVectors<AXES>(alphaColor, "color", AXES + 1);
        const bool isForPoints = node.GetSwitch("colorPerVertex", true) && node.GetNumbers("colorIndex").empty();
        this->mesh.colors.resize(isForPoints && this->mesh.colors.size() == this->mesh.points.size() ? this->mesh.colors.size() : 0);
        this->hasOwnNormals = node.GetSwitch("normalPerVertex", true);
    }

    [[nodiscard]] NModelMesh Read()
    {
        const QByteArray& type = this->node.type;
        const bool isLine = type == "IndexedLineSet" || type == "LineSet";
        if(type == "IndexedFaceSet" || type == "IndexedLineSet")
        {
            ReadPolygons(this->node.GetNumbers("coordIndex"), isLine);
        }
        else if(type.startsWith("Indexed"))
        {
            // A strip or a fan ends with -1. The other kinds have faces of the same size.
            std::vector<double> indices = this->node.GetNumbers("index");
            indices.push_back(-1);
            size_t start = 0;
            for(size_t pos = 0; pos < indices.size(); pos++)
            {
                if(indices[pos] < 0)
                {
                    AddRun(std::span(indices).subspan(start, pos - start));
                    start = pos + 1;
                }
            }
        }
        else if(type == "PointSet")
        {
            for(quint32 point = 0; point < this->mesh.points.size(); point++)
            {
                this->mesh.corners.push_back({ point });
                this->mesh.EndFace();
            }
        }
        else
        {
            std::vector<double> indices(this->mesh.points.size());
            std::iota(indices.begin(), indices.end(), 0.0);
            const std::vector<double> counts = this->node.GetNumbers(type == "TriangleStripSet" ? "stripCount" : type == "TriangleFanSet" ? "fanCount"
                                                                                                                                          : "vertexCount");
            size_t start = 0;
            for(const double count : counts)
            {
                if(!(count >= 0 && count <= static_cast<double>(indices.size() - start)))
                {
                    ThrowDamaged();
                }
                const std::span<const double> run = std::span(indices).subspan(start, static_cast<size_t>(count));
                if(isLine)
                {
                    AddLine(run);
                }
                else
                {
                    AddRun(run);
                }
                start += static_cast<size_t>(count);
            }
            if(counts.empty())
            {
                AddRun(indices);
            }
        }
        if(!this->node.GetSwitch("ccw", true))
        {
            size_t start = 0;
            for(const NModelMesh::NFace& face : this->mesh.faces)
            {
                std::reverse(this->mesh.corners.begin() + static_cast<ptrdiff_t>(start), this->mesh.corners.begin() + static_cast<ptrdiff_t>(face.end));
                start = face.end;
            }
        }
        return std::move(this->mesh);
    }

private:
    [[nodiscard]] static quint32 ToIndex(double value, size_t count)
    {
        return value >= 0 && value < static_cast<double>(count) ? static_cast<quint32>(value) : NModelMesh::NONE;
    }

    void AddCorner(double point, double coord, double normal)
    {
        const quint32 index = ToIndex(point, this->mesh.points.size());
        if(index == NModelMesh::NONE)
        {
            ThrowDamaged();
        }
        this->mesh.corners.push_back({ index, ToIndex(coord, this->mesh.coords.size()), ToIndex(normal, this->mesh.normals.size()) });
    }

    void AddLine(std::span<const double> run)
    {
        for(size_t pos = 1; pos < run.size(); pos++)
        {
            AddCorner(run[pos - 1], -1, -1);
            AddCorner(run[pos], -1, -1);
            this->mesh.EndFace();
        }
    }

    void ReadPolygons(std::vector<double> indices, bool isLine)
    {
        indices.push_back(-1);
        size_t start = 0;
        size_t face = 0;
        for(size_t pos = 0; pos < indices.size(); pos++)
        {
            if(indices[pos] >= 0)
            {
                continue;
            }
            const std::span<const double> run = std::span(indices).subspan(start, pos - start);
            if(isLine)
            {
                AddLine(run);
            }
            else if(run.size() >= AXES)
            {
                for(size_t corner = start; corner < pos; corner++)
                {
                    const double normalPlace = this->hasOwnNormals ? indices[corner] : static_cast<double>(face);
                    AddCorner(indices[corner], GetIndex(this->coordIndices, corner, indices[corner]), this->hasOwnNormals ? GetIndex(this->normalIndices, corner, normalPlace) : GetIndex(this->normalIndices, face, normalPlace));
                }
                this->mesh.EndFace();
            }
            start = pos + 1;
            face++;
        }
    }

    [[nodiscard]] static double GetIndex(const std::vector<double>& indices, size_t place, double missing)
    {
        double index = missing;
        if(!indices.empty())
        {
            index = place < indices.size() ? indices[place] : -1;
        }
        return index;
    }

    // Makes the faces of a strip, of a fan, or of a list.
    void AddRun(std::span<const double> run)
    {
        const bool isStrip = this->node.type.contains("Strip");
        const bool isFan = this->node.type.contains("Fan");
        const size_t size = this->node.type.contains("Quad") ? 4 : 3;
        const size_t step = isStrip || isFan ? 1 : size;
        for(size_t start = 0; start + size <= run.size(); start += step)
        {
            std::array<size_t, 4> places{ start, start + 1, start + 2, start + 3 };
            if(isFan)
            {
                places[0] = 0;
            }
            else if(isStrip && start % 2 != 0)
            {
                std::swap(places[0], places[1]);
            }
            for(size_t corner = 0; corner < size; corner++)
            {
                const double point = run[places[corner]];
                AddCorner(point, point, point);
            }
            this->mesh.EndFace();
        }
    }

    const NSceneNode& node;
    NModelMesh mesh;
    std::vector<double> coordIndices;
    std::vector<double> normalIndices;
    bool hasOwnNormals = true; // or one for each face
};

// Joins the points of a grid with faces. The rows go up, and the columns to the right.
void AddGrid(NModelMesh& mesh, size_t rows, size_t columns, bool isTurned)
{
    for(size_t row = 0; row + 1 < rows; row++)
    {
        for(size_t column = 0; column + 1 < columns; column++)
        {
            const quint32 corner = static_cast<quint32>(row * columns + column);
            const quint32 above = static_cast<quint32>(corner + columns);
            std::array<quint32, 4> points{ corner, corner + 1, above + 1, above };
            if(isTurned)
            {
                std::ranges::reverse(points);
            }
            for(const quint32 point : points)
            {
                mesh.corners.push_back({ point });
            }
            mesh.EndFace();
        }
    }
}

[[nodiscard]] NModelMesh MakeHills(const NSceneNode& node)
{
    const double columns = node.GetNumber("xDimension", 0);
    const double rows = node.GetNumber("zDimension", 0);
    const double width = node.GetNumber("xSpacing", 1);
    const double depth = node.GetNumber("zSpacing", 1);
    const std::vector<double> heights = node.GetNumbers("height");
    NModelMesh mesh;
    if(!(columns >= 2 && rows >= 2 && columns * rows <= static_cast<double>(heights.size())))
    {
        return mesh;
    }
    const size_t columnCount = static_cast<size_t>(columns);
    const size_t rowCount = static_cast<size_t>(rows);
    for(size_t index = 0; index < rowCount * columnCount; index++)
    {
        mesh.points.push_back({ static_cast<float>(static_cast<double>(index % columnCount) * width), static_cast<float>(heights[index]), static_cast<float>(static_cast<double>(index / columnCount) * depth) });
    }
    AddGrid(mesh, rowCount, columnCount, node.GetSwitch("ccw", true));
    return mesh;
}

// An outline that is moved along a line
[[nodiscard]] NModelMesh MakeExtrusion(const NSceneNode& node)
{
    const auto readOr = [&node](const QByteArray& field, std::vector<double> missing)
    {
        const std::vector<double> numbers = node.GetNumbers(field);
        return numbers.empty() ? missing : numbers;
    };
    const std::vector<double> outline = readOr("crossSection", { 1, 1, 1, -1, -1, -1, -1, 1, 1, 1 });
    const std::vector<double> spine = readOr("spine", { 0, 0, 0, 0, 1, 0 });
    const std::vector<double> scales = readOr("scale", { 1, 1 });
    const std::vector<double> turns = readOr("orientation", { 0, 0, 1, 0 });
    const size_t rows = spine.size() / AXES;
    const size_t columns = outline.size() / 2;
    NModelMesh mesh;
    if(rows < 2 || columns < 2 || rows * columns > NModelFiles::MAX_POINTS)
    {
        return mesh;
    }
    const auto getSpine = [&spine](size_t row)
    {
        return NVector{ spine[row * AXES], spine[row * AXES + 1], spine[row * AXES + 2] };
    };
    const bool isClosed = getSpine(0) == getSpine(rows - 1) && rows > 2;
    NVector side{}; // the last directions that were not zero
    for(size_t row = 0; row < rows && GetLength(side) == 0; row++)
    {
        side = row == 0 || row + 1 == rows ? NVector{} : Cross(Subtract(getSpine(row + 1), getSpine(row)), Subtract(getSpine(row - 1), getSpine(row)));
    }
    if(GetLength(side) == 0) // a straight line
    {
        const NVector direction = Subtract(getSpine(rows - 1), getSpine(0));
        const NVector up = GetLength(Cross({ 0, 0, 1 }, direction)) == 0 ? NVector{ 0, 1, 0 } : NVector{ 0, 0, 1 };
        side = Cross(Cross(direction, up), direction);
        const double length = GetLength(side);
        side = length == 0 || direction == NVector{ 0, direction[1], 0 } ? NVector{ 0, 0, 1 } : NVector{ side[0] / length, side[1] / length, side[2] / length };
    }
    for(size_t row = 0; row < rows; row++)
    {
        const size_t before = row > 0 ? row - 1 : (isClosed ? rows - 2 : 0);
        const size_t after = row + 1 < rows ? row + 1 : (isClosed ? 1 : row);
        NVector y = Subtract(getSpine(after), getSpine(before));
        NVector z = before == row || after == row ? NVector{} : Cross(Subtract(getSpine(after), getSpine(row)), Subtract(getSpine(before), getSpine(row)));
        z = GetLength(z) == 0 ? side : z;
        // Neighbors do not turn over.
        if(z[0] * side[0] + z[1] * side[1] + z[2] * side[2] < 0)
        {
            z = { -z[0], -z[1], -z[2] };
        }
        side = z;
        NVector x = Cross(y, z);
        for(NVector* const axis : { &x, &y, &z })
        {
            const double length = GetLength(*axis);
            for(double& part : *axis)
            {
                part = length == 0 ? 0 : part / length;
            }
        }
        NModelPlace frame;
        frame.cells = { x[0], x[1], x[2], 0, y[0], y[1], y[2], 0, z[0], z[1], z[2], 0, 0, 0, 0, 1 };
        const size_t scale = std::min(row, scales.size() / 2 - 1) * 2;
        const size_t turn = std::min(row, turns.size() / 4 - 1) * 4;
        const NVector origin = getSpine(row);
        const NModelPlace place = NModelPlace::Move(origin[0], origin[1], origin[2]) * frame * MakeTurn({ turns[turn], turns[turn + 1], turns[turn + 2], turns[turn + 3] });
        for(size_t column = 0; column < columns; column++)
        {
            const NVector point = place.MapPoint(outline[column * 2] * scales[scale], 0, outline[column * 2 + 1] * scales[scale + 1]);
            mesh.points.push_back({ static_cast<float>(point[0]), static_cast<float>(point[1]), static_cast<float>(point[2]) });
        }
    }
    const bool isTurned = !node.GetSwitch("ccw", true);
    AddGrid(mesh, rows, columns, !isTurned);
    const bool isLoop = outline[0] == outline[(columns - 1) * 2] && outline[1] == outline[(columns - 1) * 2 + 1];
    const size_t capSize = isLoop ? columns - 1 : columns;
    for(const bool isEnd : { false, true })
    {
        if(node.GetSwitch(isEnd ? "endCap" : "beginCap", true) && !isClosed)
        {
            for(size_t column = 0; column < capSize; column++)
            {
                const size_t place = isEnd != isTurned ? capSize - 1 - column : column;
                mesh.corners.push_back({ static_cast<quint32>((isEnd ? rows - 1 : 0) * columns + place) });
            }
            mesh.EndFace();
        }
    }
    return mesh;
}

[[nodiscard]] NModelMesh MakeMesh(const NSceneNode& node)
{
    NModelMesh mesh;
    if(node.type == "Box")
    {
        const NVector size = node.GetVector<AXES>("size", { 2, 2, 2 });
        mesh = NModelShapes::MakeBox(size[0], size[1], size[2]);
    }
    else if(node.type == "Sphere")
    {
        mesh = NModelShapes::MakeSphere(node.GetNumber("radius", 1));
    }
    else if(node.type == "Cylinder")
    {
        const double radius = node.GetNumber("radius", 1);
        mesh = NModelShapes::MakeCylinder(radius, radius, node.GetNumber("height", 2), node.GetSwitch("top", true), node.GetSwitch("bottom", true), node.GetSwitch("side", true));
    }
    else if(node.type == "Cone")
    {
        mesh = NModelShapes::MakeCylinder(0, node.GetNumber("bottomRadius", 1), node.GetNumber("height", 2), false, node.GetSwitch("bottom", true), node.GetSwitch("side", true));
    }
    else if(node.type == "ElevationGrid")
    {
        mesh = MakeHills(node);
    }
    else if(node.type == "Extrusion")
    {
        mesh = MakeExtrusion(node);
    }
    else
    {
        mesh = NGeometryReader(node).Read();
    }
    return mesh;
}

class NSceneReader final
{
public:
    NSceneReader(NPackedReader& reader, NSceneNodePtr root)
        : files(reader)
        , root(std::move(root))
    {
    }

    void Read()
    {
        AddNode(*this->root, NModelPlace(), {}, 0);
        this->files.Finish();
    }

private:
    void AddNode(const NSceneNode& node, const NModelPlace& place, const QByteArray& name, int depth)
    {
        constexpr int MAX_DEPTH = 200;
        constexpr int MAX_COUNT = 200'000;
        this->count++;
        if(depth > MAX_DEPTH || this->count > MAX_COUNT) // the same thing can be used again and again
        {
            ThrowDamaged();
        }
        const QByteArray& known = node.name.isEmpty() ? name : node.name;
        if(node.type == "Shape")
        {
            AddShape(node, place, known);
            return;
        }
        const bool isPlaced = node.type == "Transform" || node.type == "HAnimJoint" || node.type == "HAnimHumanoid" || node.type == "HAnimSite" || node.type == "CADPart";
        const NModelPlace inner = isPlaced ? place * ReadPlace(node) : place;
        size_t first = 0;
        size_t end = node.children.size();
        if(node.type == "LOD") // the finest one comes first
        {
            end = std::min<size_t>(end, 1);
        }
        else if(node.type == "Switch")
        {
            const double choice = node.GetNumber("whichChoice", -1);
            first = choice >= 0 && choice < static_cast<double>(end) ? static_cast<size_t>(choice) : end;
            end = std::min(first + 1, end);
        }
        for(size_t index = first; index < end; index++)
        {
            AddNode(*node.children[index], inner, known, depth + 1);
        }
    }

    void AddShape(const NSceneNode& shape, const NModelPlace& place, const QByteArray& name)
    {
        const NSceneNode* const geometry = shape.Find({ "IndexedFaceSet", "IndexedTriangleSet", "IndexedTriangleStripSet", "IndexedTriangleFanSet", "TriangleSet", "TriangleStripSet", "TriangleFanSet",
                                                        "IndexedQuadSet", "QuadSet", "IndexedLineSet", "LineSet", "PointSet", "Box", "Sphere", "Cylinder", "Cone", "ElevationGrid", "Extrusion" });
        if(geometry == nullptr)
        {
            return;
        }
        const int material = AddMaterial(shape.Find({ "Appearance" }));
        const QByteArray& label = geometry->name.isEmpty() ? name : geometry->name;
        this->files.AddMesh(QString::fromUtf8(label), [scene = this->root, geometry, material]
                            {
                                auto mesh = std::make_shared<NModelMesh>(MakeMesh(*geometry));
                                for(NModelMesh::NFace& face : mesh->faces)
                                {
                                    face.material = material;
                                }
                                return mesh;
                            },
                            place);
    }

    [[nodiscard]] int AddMaterial(const NSceneNode* appearance)
    {
        if(appearance == nullptr)
        {
            return -1;
        }
        const auto known = this->materials.constFind(appearance);
        if(known != this->materials.cend())
        {
            return *known;
        }
        NModelMaterial material;
        const NSceneNode* const colors = appearance->Find({ "Material", "TwoSidedMaterial", "PhysicalMaterial", "UnlitMaterial" });
        if(colors != nullptr)
        {
            const char* const field = colors->type == "PhysicalMaterial" ? "baseColor" : colors->type == "UnlitMaterial" ? "emissiveColor"
                                                                                                                         : "diffuseColor";
            material.color = colors->GetVector<AXES>(field, material.color);
            material.alpha = 1 - colors->GetNumber("transparency", 0);
            material.name = QString::fromUtf8(colors->name);
        }
        const NSceneNode* texture = appearance->Find({ "ImageTexture" });
        const NSceneNode* const several = appearance->Find({ "MultiTexture" });
        texture = texture == nullptr && several != nullptr ? several->Find({ "ImageTexture" }) : texture;
        if(texture != nullptr)
        {
            material.texture = texture->GetFirstText("url");
        }
        material.name = material.name.isEmpty() ? QString::fromUtf8(appearance->name) : material.name;
        const int number = this->files.AddMaterial(std::move(material));
        this->materials.insert(appearance, number);
        return number;
    }

    NModelFiles files;
    NSceneNodePtr root;
    QHash<const NSceneNode*, int> materials;
    int count = 0;
};

[[nodiscard]] bool IsText(const QByteArray& head)
{
    const QByteArray start = head.startsWith("\xEF\xBB\xBF") ? head.sliced(3) : head;
    return start.startsWith("#VRML V") || start.startsWith("#X3D V");
}

}

QStringList NX3dFormat::GetSuffixes() const
{
    return { QStringLiteral("x3d"), QStringLiteral("x3dv"), QStringLiteral("wrl") };
}

bool NX3dFormat::IsMatch(const NFileReader& file) const
{
    constexpr size_t HEAD_SIZE = 1024;
    const QByteArray head = file.Peek(0, HEAD_SIZE);
    const bool isXml = (head.startsWith('<') || head.startsWith("\xEF\xBB\xBF<")) && (head.contains("<X3D") || head.contains("<!DOCTYPE X3D"));
    return isXml || IsText(head);
}

NArchiveReaderPtr NX3dFormat::Open(const NFileReaderPtr& file) const
{
    const QByteArray data = NTokenReader::ToUtf8(NDocumentFiles::Read(*file));
    if(data.startsWith("#VRML V1"))
    {
        ThrowUnsupported(QStringLiteral("VRML 1.0"));
    }
    auto reader = std::make_unique<NPackedReader>();
    NSceneReader(*reader, IsText(data) ? NSceneNode::ReadText(data) : NSceneNode::ReadXml(data)).Read();
    return reader;
}

}
