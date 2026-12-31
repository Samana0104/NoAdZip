#include "NPlyFormat.h"

#include <QtEndian>

#include "NFileSource.h"
#include "NGamePack.h"
#include "NInputBuffer.h"
#include "NModelFiles.h"
#include "NTextScanner.h"

namespace NoAdZip
{

namespace
{

enum class NNumberKind
{
    INT8,
    UINT8,
    INT16,
    UINT16,
    INT32,
    UINT32,
    FLOAT,
    DOUBLE
};

struct NProperty
{
    QByteArray name;
    NNumberKind kind = NNumberKind::FLOAT;
    std::optional<NNumberKind> countKind; // for lists
};

struct NElement
{
    QByteArray name;
    quint64 count = 0;
    std::vector<NProperty> properties;

    [[nodiscard]] std::optional<size_t> Find(std::initializer_list<QByteArrayView> names) const
    {
        for(const QByteArrayView name : names)
        {
            const auto found = std::ranges::find(this->properties, name, &NProperty::name);
            if(found != this->properties.end())
            {
                return static_cast<size_t>(found - this->properties.begin());
            }
        }
        return std::nullopt;
    }
};

struct NHeader
{
    enum class NEncoding
    {
        TEXT,
        LITTLE,
        BIG
    };

    NEncoding encoding = NEncoding::TEXT;
    std::vector<NElement> elements;
    QStringList textures;
    quint64 end = 0;
};

[[nodiscard]] NNumberKind GetKind(const QByteArray& name)
{
    static const QHash<QByteArray, NNumberKind> KINDS{
        { "char", NNumberKind::INT8 },
        { "int8", NNumberKind::INT8 },
        { "uchar", NNumberKind::UINT8 },
        { "uint8", NNumberKind::UINT8 },
        { "short", NNumberKind::INT16 },
        { "int16", NNumberKind::INT16 },
        { "ushort", NNumberKind::UINT16 },
        { "uint16", NNumberKind::UINT16 },
        { "int", NNumberKind::INT32 },
        { "int32", NNumberKind::INT32 },
        { "uint", NNumberKind::UINT32 },
        { "uint32", NNumberKind::UINT32 },
        { "float", NNumberKind::FLOAT },
        { "float32", NNumberKind::FLOAT },
        { "double", NNumberKind::DOUBLE },
        { "float64", NNumberKind::DOUBLE },
    };
    const auto kind = KINDS.constFind(name);
    if(kind == KINDS.cend())
    {
        ThrowDamaged();
    }
    return *kind;
}

[[nodiscard]] NHeader ReadHeader(const NFileReaderPtr& file)
{
    constexpr quint64 MAX_SIZE = 1024 * 1024;
    NTextScanner scanner(file);
    NHeader header;
    while(true)
    {
        if(scanner.IsAtEnd() || scanner.GetPos() > MAX_SIZE)
        {
            ThrowDamaged();
        }
        const QByteArray line = scanner.ReadLine().simplified();
        const QList<QByteArray> words = line.split(' ');
        const QByteArray& key = words.front();
        if(key == "end_header")
        {
            break;
        }
        if(key == "format" && words.size() > 1)
        {
            header.encoding = words[1] == "ascii" ? NHeader::NEncoding::TEXT : words[1] == "binary_big_endian" ? NHeader::NEncoding::BIG
                                                                                                               : NHeader::NEncoding::LITTLE;
        }
        else if(key == "comment" && words.size() > 2 && words[1].compare("TextureFile", Qt::CaseInsensitive) == 0)
        {
            header.textures.push_back(QString::fromUtf8(line.mid(line.indexOf(words[1]) + words[1].size() + 1)));
        }
        else if(key == "element" && words.size() > 2)
        {
            header.elements.push_back({ words[1], words[2].toULongLong(), {} });
        }
        else if(key == "property" && !header.elements.empty() && words.size() > 2)
        {
            NProperty property;
            property.name = words.back();
            const bool isList = words[1] == "list";
            constexpr qsizetype LIST_SIZE = 5; // property list <count type> <type> <name>
            if(isList && words.size() < LIST_SIZE)
            {
                ThrowDamaged();
            }
            if(isList)
            {
                property.countKind = GetKind(words[2]);
            }
            property.kind = GetKind(words[isList ? 3 : 1]);
            header.elements.back().properties.push_back(std::move(property));
        }
    }
    header.end = scanner.GetPos();
    return header;
}

// Reads the numbers behind the header, one after another.
class NValueReader
{
public:
    NValueReader() = default;
    virtual ~NValueReader() = default;
    NValueReader(const NValueReader&) = delete;
    NValueReader& operator=(const NValueReader&) = delete;

    [[nodiscard]] virtual double Read(NNumberKind kind) = 0;
};

class NTextValues final : public NValueReader
{
public:
    NTextValues(NFileReaderPtr file, quint64 start)
        : scanner(std::move(file), start)
    {
    }

    [[nodiscard]] double Read([[maybe_unused]] NNumberKind kind) override
    {
        const double number = this->scanner.ReadNumber();
        return number;
    }

private:
    NTextScanner scanner;
};

class NBinaryValues final : public NValueReader
{
public:
    NBinaryValues(const NFileReaderPtr& file, quint64 start, bool isBig)
        : input(std::make_unique<NFileSource>(file, start, file->GetSize() - start))
        , isBig(isBig)
    {
    }

    [[nodiscard]] double Read(NNumberKind kind) override
    {
        double number = 0;
        switch(kind)
        {
        case NNumberKind::INT8:
            number = Take<qint8>();
            break;
        case NNumberKind::UINT8:
            number = Take<quint8>();
            break;
        case NNumberKind::INT16:
            number = Take<qint16>();
            break;
        case NNumberKind::UINT16:
            number = Take<quint16>();
            break;
        case NNumberKind::INT32:
            number = Take<qint32>();
            break;
        case NNumberKind::UINT32:
            number = Take<quint32>();
            break;
        case NNumberKind::FLOAT:
            number = std::bit_cast<float>(Take<quint32>());
            break;
        case NNumberKind::DOUBLE:
            number = std::bit_cast<double>(Take<quint64>());
            break;
        }
        return number;
    }

private:
    template <typename T>
    [[nodiscard]] T Take()
    {
        std::array<quint8, sizeof(T)> bytes{};
        this->input.ReadExact(bytes.data(), bytes.size());
        const T value = this->isBig ? qFromBigEndian<T>(bytes.data()) : qFromLittleEndian<T>(bytes.data());
        return value;
    }

    NInputBuffer input;
    bool isBig = false;
};

// One row of an element. The numbers of all properties are in one list.
struct NRow
{
    std::vector<double> numbers;
    std::vector<size_t> starts; // of each property, and the end

    [[nodiscard]] double Get(size_t property) const
    {
        return this->starts[property] < this->starts[property + 1] ? this->numbers[this->starts[property]] : 0;
    }
    [[nodiscard]] std::span<const double> GetList(size_t property) const
    {
        const std::span<const double> list = std::span(this->numbers).subspan(this->starts[property], this->starts[property + 1] - this->starts[property]);
        return list;
    }
};

void ReadRow(NValueReader& values, const NElement& element, NRow& row)
{
    row.numbers.clear();
    row.starts.assign(1, 0);
    for(const NProperty& property : element.properties)
    {
        size_t count = 1;
        if(property.countKind.has_value())
        {
            constexpr double MAX_COUNT = NModelFiles::MAX_POINTS;
            const double stored = values.Read(*property.countKind);
            if(!(stored >= 0 && stored <= MAX_COUNT))
            {
                ThrowDamaged();
            }
            count = static_cast<size_t>(stored);
        }
        for(size_t index = 0; index < count; index++)
        {
            row.numbers.push_back(values.Read(property.kind));
        }
        row.starts.push_back(row.numbers.size());
    }
}

template <size_t SIZE>
using NPlaces = std::optional<std::array<size_t, SIZE>>;

template <size_t SIZE>
[[nodiscard]] NPlaces<SIZE> FindAll(const NElement& element, const std::array<std::initializer_list<QByteArrayView>, SIZE>& names)
{
    std::array<size_t, SIZE> places{};
    for(size_t index = 0; index < SIZE; index++)
    {
        const std::optional<size_t> place = element.Find(names[index]);
        if(!place.has_value())
        {
            return std::nullopt;
        }
        places[index] = *place;
    }
    return places;
}

template <size_t SIZE>
void AddValues(const NRow& row, const NPlaces<SIZE>& places, std::vector<std::array<float, SIZE>>& out)
{
    if(places.has_value())
    {
        std::array<float, SIZE> values{};
        for(size_t index = 0; index < SIZE; index++)
        {
            values[index] = static_cast<float>(row.Get((*places)[index]));
        }
        out.push_back(values);
    }
}

void ReadPoints(NValueReader& values, const NElement& element, NModelMesh& mesh)
{
    const NPlaces<3> points = FindAll<3>(element, { { { "x" }, { "y" }, { "z" } } });
    const NPlaces<3> normals = FindAll<3>(element, { { { "nx" }, { "ny" }, { "nz" } } });
    const NPlaces<3> colors = FindAll<3>(element, { { { "red", "diffuse_red", "r" }, { "green", "diffuse_green", "g" }, { "blue", "diffuse_blue", "b" } } });
    const NPlaces<2> coords = FindAll<2>(element, { { { "s", "u", "texture_u" }, { "t", "v", "texture_v" } } });
    if(!points.has_value())
    {
        ThrowDamaged();
    }
    float colorScale = 1;
    if(colors.has_value() && element.properties[colors->front()].kind == NNumberKind::UINT8)
    {
        colorScale = 1.0F / std::numeric_limits<quint8>::max();
    }
    NRow row;
    for(quint64 number = 0; number < element.count; number++)
    {
        ReadRow(values, element, row);
        AddValues(row, points, mesh.points);
        AddValues(row, normals, mesh.normals);
        AddValues(row, colors, mesh.colors);
        AddValues(row, coords, mesh.coords);
        if(colors.has_value())
        {
            for(float& color : mesh.colors.back())
            {
                color *= colorScale;
            }
        }
    }
}

[[nodiscard]] NModelMesh::NCorner MakeCorner(const NModelMesh& mesh, double index, bool hasOwnCoords)
{
    if(!(index >= 0 && index < static_cast<double>(mesh.points.size())))
    {
        ThrowDamaged();
    }
    const quint32 point = static_cast<quint32>(index);
    return { point, mesh.coords.empty() || hasOwnCoords ? NModelMesh::NONE : point, mesh.normals.empty() ? NModelMesh::NONE : point };
}

void ReadFaces(NValueReader& values, const NElement& element, NModelMesh& mesh)
{
    const std::optional<size_t> indices = element.Find({ "vertex_indices", "vertex_index" });
    const std::optional<size_t> coords = element.Find({ "texcoord" }); // two for each corner
    const std::optional<size_t> texture = element.Find({ "texnumber" });
    const bool isStrip = element.name == "tristrips";
    NRow row;
    for(quint64 number = 0; number < element.count; number++)
    {
        ReadRow(values, element, row);
        if(!indices.has_value())
        {
            continue;
        }
        const std::span<const double> list = row.GetList(*indices);
        if(isStrip)
        {
            size_t start = 0;
            for(size_t index = 0; index < list.size(); index++)
            {
                if(list[index] < 0) // the next strip starts
                {
                    start = index + 1;
                }
                else if(index >= start + 2)
                {
                    const bool isOdd = (index - start) % 2 != 0;
                    mesh.corners.push_back(MakeCorner(mesh, list[index - (isOdd ? 1 : 2)], false));
                    mesh.corners.push_back(MakeCorner(mesh, list[index - (isOdd ? 2 : 1)], false));
                    mesh.corners.push_back(MakeCorner(mesh, list[index], false));
                    mesh.EndFace();
                }
            }
            continue;
        }
        const std::span<const double> places = coords.has_value() ? row.GetList(*coords) : std::span<const double>();
        const bool hasOwnCoords = !places.empty() && places.size() == list.size() * 2;
        for(size_t index = 0; index < list.size(); index++)
        {
            NModelMesh::NCorner corner = MakeCorner(mesh, list[index], hasOwnCoords);
            if(hasOwnCoords)
            {
                corner.coord = static_cast<quint32>(mesh.coords.size());
                mesh.coords.push_back({ static_cast<float>(places[index * 2]), static_cast<float>(places[index * 2 + 1]) });
            }
            mesh.corners.push_back(corner);
        }
        const double material = texture.has_value() ? row.Get(*texture) : 0;
        mesh.EndFace(material >= 0 && material <= std::numeric_limits<int>::max() ? static_cast<int>(material) : 0);
    }
}

[[nodiscard]] NModelMeshPtr LoadMesh(const NFileReaderPtr& file, const NHeader& header)
{
    std::unique_ptr<NValueReader> values;
    if(header.encoding == NHeader::NEncoding::TEXT)
    {
        values = std::make_unique<NTextValues>(file, header.end);
    }
    else
    {
        values = std::make_unique<NBinaryValues>(file, header.end, header.encoding == NHeader::NEncoding::BIG);
    }
    auto mesh = std::make_shared<NModelMesh>();
    for(const NElement& element : header.elements)
    {
        if(element.properties.empty())
        {
            continue;
        }
        NGamePack::CheckCount(element.count, 1, file->GetSize());
        if(element.name == "vertex")
        {
            ReadPoints(*values, element, *mesh);
        }
        else
        {
            ReadFaces(*values, element, *mesh);
        }
    }
    return mesh;
}

}

QStringList NPlyFormat::GetSuffixes() const
{
    return { QStringLiteral("ply") };
}

bool NPlyFormat::IsMatch(const NFileReader& file) const
{
    constexpr size_t HEAD_SIZE = 256;
    const QByteArray head = file.Peek(0, HEAD_SIZE);
    const bool isMatch = head.startsWith("ply") && (head.contains("format ") || head.contains("element "));
    return isMatch;
}

NArchiveReaderPtr NPlyFormat::Open(const NFileReaderPtr& file) const
{
    const NHeader header = ReadHeader(file);
    auto reader = std::make_unique<NPackedReader>();
    NModelFiles files(*reader);
    for(const QString& texture : header.textures)
    {
        NModelMaterial material;
        material.name = texture.section(QLatin1Char('.'), 0, 0);
        material.texture = texture;
        files.AddMaterial(std::move(material));
    }
    files.AddMesh({}, [file, header]
                  {
                      NModelMeshPtr mesh = LoadMesh(file, header);
                      return mesh;
                  });
    files.Finish();
    return reader;
}

}
