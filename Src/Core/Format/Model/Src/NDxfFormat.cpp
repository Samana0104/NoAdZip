#include "NDxfFormat.h"

#include "NArchiveError.h"
#include "NDocumentFiles.h"
#include "NModelFiles.h"
#include "NNameDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr size_t AXES = 3;
constexpr QByteArrayView BINARY_MAGIC("AutoCAD Binary DXF\r\n\x1A\0", 22);

using NVector = std::array<double, AXES>;

// The file is a list of pairs: a number that tells the meaning, and a value.
struct NPair
{
    int code = 0;
    QByteArrayView value;

    [[nodiscard]] double GetNumber() const
    {
        const double number = this->value.toDouble();
        return std::isfinite(number) ? number : 0;
    }
    [[nodiscard]] int GetInteger() const
    {
        const int number = this->value.toInt();
        return number;
    }
};

struct NEntity
{
    QByteArray type;
    std::vector<NPair> pairs;

    [[nodiscard]] QByteArrayView Get(int code) const
    {
        const auto found = std::ranges::find(this->pairs, code, &NPair::code);
        return found == this->pairs.end() ? QByteArrayView() : found->value;
    }
    [[nodiscard]] double GetNumber(int code, double missing = 0) const
    {
        const auto found = std::ranges::find(this->pairs, code, &NPair::code);
        return found == this->pairs.end() ? missing : found->GetNumber();
    }
    [[nodiscard]] int GetInteger(int code) const
    {
        const int number = Get(code).toInt();
        return number;
    }
    // X, Y, and Z have codes that are 10 apart.
    [[nodiscard]] NVector GetPoint(int code) const
    {
        return { GetNumber(code), GetNumber(code + 10), GetNumber(code + 20) };
    }
};

using NEntities = std::vector<NEntity>;

struct NBlock
{
    NVector origin{};
    NEntities entities;
};

class NPairReader final
{
public:
    explicit NPairReader(QByteArray data)
        : data(std::move(data))
    {
    }

    [[nodiscard]] std::optional<NPair> Read()
    {
        std::optional<NPair> pair;
        bool isNumber = false;
        const int code = TakeLine().toInt(&isNumber);
        if(isNumber)
        {
            pair = NPair{ code, TakeLine() };
        }
        else if(this->pos < this->data.size())
        {
            ThrowDamaged();
        }
        return pair;
    }

private:
    [[nodiscard]] QByteArrayView TakeLine()
    {
        const qsizetype found = this->data.indexOf('\n', this->pos);
        const qsizetype end = found < 0 ? this->data.size() : found;
        const QByteArrayView line = QByteArrayView(this->data).sliced(this->pos, end - this->pos).trimmed();
        this->pos = std::min(end + 1, this->data.size());
        return line;
    }

    QByteArray data;
    qsizetype pos = 0;
};

// Shapes in a plane store their points relative to its direction.
[[nodiscard]] NModelPlace MakePlane(const NEntity& entity)
{
    constexpr double LIMIT = 1.0 / 64;
    const NVector up{ entity.GetNumber(210, 0), entity.GetNumber(220, 0), entity.GetNumber(230, 1) };
    const double length = std::hypot(up[0], up[1], up[2]);
    NModelPlace place;
    if(length > 0 && (up[0] != 0 || up[1] != 0 || up[2] < 0))
    {
        const NVector z{ up[0] / length, up[1] / length, up[2] / length };
        NVector x = std::abs(z[0]) < LIMIT && std::abs(z[1]) < LIMIT ? NVector{ z[2], 0, -z[0] } : NVector{ -z[1], z[0], 0 };
        const double size = std::hypot(x[0], x[1], x[2]);
        for(double& part : x)
        {
            part /= size;
        }
        const NVector y{ z[1] * x[2] - z[2] * x[1], z[2] * x[0] - z[0] * x[2], z[0] * x[1] - z[1] * x[0] };
        place.cells = { x[0], x[1], x[2], 0, y[0], y[1], y[2], 0, z[0], z[1], z[2], 0, 0, 0, 0, 1 };
    }
    return place;
}

class NDxfReader final
{
public:
    explicit NDxfReader(const NFileReaderPtr& file)
        : data(NDocumentFiles::Read(*file))
    {
    }

    [[nodiscard]] NArchiveReaderPtr Read()
    {
        ReadSections();
        AddEntities(this->entities, NModelPlace(), QByteArrayLiteral("0"), 0);
        for(auto& [layer, mesh] : this->meshes)
        {
            this->files.AddMesh(NNameDecoder::Decode(layer), std::move(mesh));
        }
        this->files.Finish();
        return std::move(this->reader);
    }

private:
    void ReadSections()
    {
        NPairReader pairs(this->data);
        QByteArray section;
        bool isNamed = true;
        NBlock* block = nullptr;
        NEntities* target = nullptr;
        while(const std::optional<NPair> pair = pairs.Read())
        {
            if(pair->code == 0)
            {
                target = nullptr;
                if(pair->value == "SECTION")
                {
                    isNamed = false;
                }
                else if(pair->value == "EOF")
                {
                    break;
                }
                else if(section == "ENTITIES" || (section == "BLOCKS" && block != nullptr && pair->value != "BLOCK" && pair->value != "ENDBLK"))
                {
                    target = section == "ENTITIES" ? &this->entities : &block->entities;
                    target->push_back({ pair->value.toByteArray(), {} });
                }
                else if(section == "BLOCKS")
                {
                    block = nullptr;
                    if(pair->value == "BLOCK")
                    {
                        this->lastBlock = {};
                        block = &this->lastBlock;
                    }
                }
            }
            else if(!isNamed && pair->code == 2)
            {
                section = pair->value.toByteArray();
                isNamed = true;
            }
            else if(target != nullptr)
            {
                target->back().pairs.push_back(*pair);
            }
            else if(block != nullptr && block == &this->lastBlock && pair->code == 2)
            {
                block = &this->blocks[pair->value.toByteArray()];
                *block = this->lastBlock;
            }
            else if(block != nullptr && pair->code >= 10 && pair->code <= 30 && pair->code % 10 == 0)
            {
                block->origin[static_cast<size_t>(pair->code / 10 - 1)] = pair->GetNumber();
            }
        }
    }

    void AddEntities(const NEntities& list, const NModelPlace& place, const QByteArray& parentLayer, int depth)
    {
        constexpr int MAX_DEPTH = 32;
        if(depth > MAX_DEPTH)
        {
            ThrowDamaged();
        }
        for(size_t index = 0; index < list.size(); index++)
        {
            const NEntity& entity = list[index];
            const QByteArray own = entity.Get(8).toByteArray();
            // Layer 0 in a block stands for the layer of the block.
            const QByteArray layer = own.isEmpty() || own == "0" ? parentLayer : own;
            if(entity.type == "INSERT")
            {
                AddInsert(entity, place, layer, depth);
            }
            else if(entity.type == "3DFACE" || entity.type == "SOLID" || entity.type == "TRACE")
            {
                AddFace(entity, place, this->meshes[layer]);
            }
            else if(entity.type == "LINE")
            {
                AddShape(this->meshes[layer], place, std::array{ entity.GetPoint(10), entity.GetPoint(11) }, false);
            }
            else if(entity.type == "POINT")
            {
                AddShape(this->meshes[layer], place, std::array<NVector, 1>{ entity.GetPoint(10) }, false);
            }
            else if(entity.type == "CIRCLE" || entity.type == "ARC")
            {
                AddArc(entity, place, this->meshes[layer]);
            }
            else if(entity.type == "LWPOLYLINE")
            {
                AddFlatLine(entity, place, this->meshes[layer]);
            }
            else if(entity.type == "POLYLINE")
            {
                const size_t first = index + 1;
                while(index + 1 < list.size() && list[index + 1].type == "VERTEX")
                {
                    index++;
                }
                AddPolyline(entity, std::span(list).subspan(first, index + 1 - first), place, this->meshes[layer]);
            }
            else if(entity.type == "MESH")
            {
                AddMesh(entity, place, this->meshes[layer]);
            }
        }
    }

    void CountPoints(size_t count)
    {
        this->pointCount += count;
        if(this->pointCount > NModelFiles::MAX_POINTS / 10) // a small file can repeat its blocks many times
        {
            ThrowDamaged();
        }
    }

    [[nodiscard]] static quint32 AddPoint(NModelMesh& mesh, const NModelPlace& place, const NVector& point)
    {
        const NVector mapped = place.MapPoint(point[0], point[1], point[2]);
        mesh.points.push_back({ static_cast<float>(mapped[0]), static_cast<float>(mapped[1]), static_cast<float>(mapped[2]) });
        return static_cast<quint32>(mesh.points.size() - 1);
    }

    // A line through the points, or a face
    void AddShape(NModelMesh& mesh, const NModelPlace& place, std::span<const NVector> points, bool isFace, bool isClosed = false)
    {
        CountPoints(points.size());
        const quint32 first = static_cast<quint32>(mesh.points.size());
        const quint32 count = static_cast<quint32>(points.size());
        for(quint32 number = 0; number < count; number++)
        {
            static_cast<void>(AddPoint(mesh, place, points[number]));
            if(!isFace && (number > 0 || count == 1))
            {
                if(count > 1)
                {
                    mesh.corners.push_back({ first + number - 1 });
                }
                mesh.corners.push_back({ first + number });
                mesh.EndFace();
            }
            else if(isFace)
            {
                mesh.corners.push_back({ first + number });
            }
        }
        if(isClosed && !isFace && count > 2)
        {
            mesh.corners.push_back({ first + count - 1 });
            mesh.corners.push_back({ first });
        }
        mesh.EndFace();
    }

    void AddFace(const NEntity& entity, const NModelPlace& place, NModelMesh& mesh)
    {
        std::vector<NVector> points{ entity.GetPoint(10), entity.GetPoint(11), entity.GetPoint(12) };
        const NVector last = entity.Get(13).isEmpty() ? points.back() : entity.GetPoint(13);
        const bool isFlat = entity.type != "3DFACE";
        if(last != points.back())
        {
            points.push_back(last);
            if(isFlat) // these go from side to side
            {
                std::swap(points[2], points[3]);
            }
        }
        AddShape(mesh, isFlat ? place * MakePlane(entity) : place, points, true);
    }

    void AddArc(const NEntity& entity, const NModelPlace& place, NModelMesh& mesh)
    {
        constexpr int STEPS = 48; // of a whole circle
        constexpr double CIRCLE = 360;
        const bool isCircle = entity.type == "CIRCLE";
        const double start = isCircle ? 0 : entity.GetNumber(50);
        double size = isCircle ? CIRCLE : std::fmod(entity.GetNumber(51) - start, CIRCLE);
        size += size <= 0 ? CIRCLE : 0;
        const int steps = std::clamp(static_cast<int>(std::ceil(size / CIRCLE * STEPS)), 1, STEPS);
        const NVector center = entity.GetPoint(10);
        const double radius = entity.GetNumber(40);
        std::vector<NVector> points;
        for(int step = 0; step <= steps - (isCircle ? 1 : 0); step++)
        {
            const double angle = (start + size * step / steps) * 2 * std::numbers::pi / CIRCLE;
            points.push_back({ center[0] + radius * std::cos(angle), center[1] + radius * std::sin(angle), center[2] });
        }
        AddShape(mesh, place * MakePlane(entity), points, false, isCircle);
    }

    void AddFlatLine(const NEntity& entity, const NModelPlace& place, NModelMesh& mesh)
    {
        const double height = entity.GetNumber(38);
        std::vector<NVector> points;
        for(const NPair& pair : entity.pairs)
        {
            if(pair.code == 10)
            {
                points.push_back({ pair.GetNumber(), 0, height });
            }
            else if(pair.code == 20 && !points.empty())
            {
                points.back()[1] = pair.GetNumber();
            }
        }
        const bool isClosed = (entity.GetInteger(70) & 1) != 0;
        AddShape(mesh, place * MakePlane(entity), points, false, isClosed);
    }

    void AddPolyline(const NEntity& line, std::span<const NEntity> vertices, const NModelPlace& place, NModelMesh& mesh)
    {
        constexpr int CLOSED = 1;
        constexpr int IN_SPACE = 8;
        constexpr int GRID = 16;
        constexpr int CLOSED_ROWS = 32;
        constexpr int FACES = 64;
        constexpr int HAS_POINT = 64; // of a vertex
        constexpr int IS_FACE = 128;
        const int flags = line.GetInteger(70);
        if((flags & (GRID | FACES)) == 0)
        {
            std::vector<NVector> points;
            for(const NEntity& vertex : vertices)
            {
                points.push_back(vertex.GetPoint(10));
            }
            AddShape(mesh, (flags & IN_SPACE) != 0 ? place : place * MakePlane(line), points, false, (flags & CLOSED) != 0);
            return;
        }
        CountPoints(vertices.size());
        std::vector<quint32> points;
        for(const NEntity& vertex : vertices)
        {
            const int kind = vertex.GetInteger(70);
            if((flags & GRID) != 0 || (kind & IS_FACE) == 0 || (kind & HAS_POINT) != 0)
            {
                points.push_back(AddPoint(mesh, place, vertex.GetPoint(10)));
            }
        }
        if((flags & FACES) != 0)
        {
            for(const NEntity& vertex : vertices)
            {
                const int kind = vertex.GetInteger(70);
                if((kind & IS_FACE) == 0 || (kind & HAS_POINT) != 0)
                {
                    continue;
                }
                for(int code = 71; code <= 74; code++)
                {
                    const size_t point = static_cast<size_t>(std::abs(static_cast<qint64>(vertex.GetInteger(code)))); // hidden edges are negative
                    if(point > points.size())
                    {
                        ThrowDamaged();
                    }
                    if(point > 0)
                    {
                        mesh.corners.push_back({ points[point - 1] });
                    }
                }
                mesh.EndFace();
            }
            return;
        }
        const qint64 rows = line.GetInteger(71);
        const qint64 columns = line.GetInteger(72);
        if(rows < 1 || columns < 1 || rows * columns > static_cast<qint64>(points.size()))
        {
            return;
        }
        const auto get = [&points, rows, columns](qint64 row, qint64 column)
        {
            return points[static_cast<size_t>((row % rows) * columns + column % columns)];
        };
        const qint64 rowSteps = (flags & CLOSED) != 0 ? rows : rows - 1;
        const qint64 columnSteps = (flags & CLOSED_ROWS) != 0 ? columns : columns - 1;
        for(qint64 row = 0; row < rowSteps; row++)
        {
            for(qint64 column = 0; column < columnSteps; column++)
            {
                for(const quint32 point : { get(row, column), get(row, column + 1), get(row + 1, column + 1), get(row + 1, column) })
                {
                    mesh.corners.push_back({ point });
                }
                mesh.EndFace();
            }
        }
    }

    // The newer kind of mesh: a list of points, then a list of faces that starts each one with its size
    void AddMesh(const NEntity& entity, const NModelPlace& place, NModelMesh& mesh)
    {
        std::vector<NVector> points;
        std::vector<int> faces;
        bool isInFaces = false;
        bool isInEdges = false;
        for(const NPair& pair : entity.pairs)
        {
            isInFaces = isInFaces || pair.code == 93;
            isInEdges = isInEdges || pair.code == 94;
            if(!isInFaces && pair.code == 10)
            {
                points.push_back({ pair.GetNumber(), 0, 0 });
            }
            else if(!isInFaces && (pair.code == 20 || pair.code == 30) && !points.empty())
            {
                points.back()[static_cast<size_t>(pair.code / 10 - 1)] = pair.GetNumber();
            }
            else if(isInFaces && !isInEdges && pair.code == 90)
            {
                faces.push_back(pair.GetInteger());
            }
        }
        CountPoints(points.size());
        const quint32 first = static_cast<quint32>(mesh.points.size());
        for(const NVector& point : points)
        {
            static_cast<void>(AddPoint(mesh, place, point));
        }
        size_t pos = 0;
        while(pos < faces.size())
        {
            const size_t size = static_cast<size_t>(std::max(faces[pos], 0));
            pos++;
            for(size_t corner = 0; corner < size; corner++)
            {
                if(pos >= faces.size() || faces[pos] < 0 || static_cast<size_t>(faces[pos]) >= points.size())
                {
                    ThrowDamaged();
                }
                mesh.corners.push_back({ first + static_cast<quint32>(faces[pos]) });
                pos++;
            }
            mesh.EndFace();
        }
    }

    void AddInsert(const NEntity& entity, const NModelPlace& place, const QByteArray& layer, int depth)
    {
        constexpr int MAX_COUNT = 1'000'000;
        const auto block = this->blocks.constFind(entity.Get(2).toByteArray());
        if(block == this->blocks.cend())
        {
            return;
        }
        const NVector move = entity.GetPoint(10);
        const NModelPlace turned = place * MakePlane(entity);
        const NModelPlace inner = NModelPlace::TurnAxis(2, entity.GetNumber(50)) * NModelPlace::Scale(entity.GetNumber(41, 1), entity.GetNumber(42, 1), entity.GetNumber(43, 1)) * NModelPlace::Move(-block->origin[0], -block->origin[1], -block->origin[2]);
        const int columns = std::max(entity.GetInteger(70), 1);
        const int rows = std::max(entity.GetInteger(71), 1);
        for(int row = 0; row < rows; row++)
        {
            for(int column = 0; column < columns; column++)
            {
                this->insertCount++;
                if(this->insertCount > MAX_COUNT)
                {
                    ThrowDamaged();
                }
                const NModelPlace cell = NModelPlace::Move(move[0], move[1], move[2]) * NModelPlace::TurnAxis(2, entity.GetNumber(50)) * NModelPlace::Move(column * entity.GetNumber(44), row * entity.GetNumber(45), 0) * NModelPlace::TurnAxis(2, -entity.GetNumber(50));
                AddEntities(block->entities, turned * cell * inner, layer, depth + 1);
            }
        }
    }

    QByteArray data; // the entities point into this
    NEntities entities;
    QHash<QByteArray, NBlock> blocks;
    NBlock lastBlock;                        // until its name is known
    std::map<QByteArray, NModelMesh> meshes; // by layer
    std::unique_ptr<NPackedReader> reader = std::make_unique<NPackedReader>();
    NModelFiles files{ *this->reader };
    quint64 pointCount = 0;
    int insertCount = 0;
};

}

QStringList NDxfFormat::GetSuffixes() const
{
    return { QStringLiteral("dxf") };
}

bool NDxfFormat::IsMatch(const NFileReader& file) const
{
    constexpr size_t HEAD_SIZE = 4096;
    const QByteArray head = file.Peek(0, HEAD_SIZE);
    if(head.startsWith(BINARY_MAGIC))
    {
        return true;
    }
    // Comments have the number 999. The first other pair starts a section.
    const QList<QByteArray> lines = head.split('\n');
    qsizetype line = 0;
    while(line + 1 < lines.size() && lines[line].trimmed() == "999")
    {
        line += 2;
    }
    const bool isMatch = line + 3 < lines.size() && lines[line].trimmed() == "0" && lines[line + 1].trimmed() == "SECTION" && lines[line + 2].trimmed() == "2";
    return isMatch;
}

NArchiveReaderPtr NDxfFormat::Open(const NFileReaderPtr& file) const
{
    if(file->Peek(0, BINARY_MAGIC.size()) == BINARY_MAGIC)
    {
        ThrowUnsupported(QStringLiteral("binary DXF"));
    }
    NArchiveReaderPtr reader = NDxfReader(file).Read();
    return reader;
}

}
