#include "NAlembicFormat.h"

#include "NAlembicFile.h"
#include "NArchiveError.h"
#include "NModelFiles.h"

namespace NoAdZip
{

namespace
{

using NAlembicFilePtr = std::shared_ptr<const NAlembicFile>;
using NProperty = NAlembicFile::NProperty;
using NProperties = NAlembicFile::NProperties;

template <size_t SIZE>
[[nodiscard]] std::vector<std::array<float, SIZE>> Group(const std::vector<double>& numbers)
{
    std::vector<std::array<float, SIZE>> groups(numbers.size() / SIZE);
    for(size_t index = 0; index < groups.size() * SIZE; index++)
    {
        groups[index / SIZE][index % SIZE] = static_cast<float>(numbers[index]);
    }
    return groups;
}

// Values for the corners, such as the normals. They can be a list, or a group with a list and the numbers of its items.
struct NCornerValues
{
    std::vector<double> numbers;
    std::vector<double> indices;
    bool hasIndices = false;
    QByteArray scope;

    NCornerValues(const NAlembicFile& file, const NProperty* property)
    {
        if(property == nullptr)
        {
            return;
        }
        this->scope = NAlembicFile::GetDetail(property->details, "geoScope");
        if(property->isGroup)
        {
            const NProperties parts = file.ReadProperties(*property);
            const NProperty* const list = NAlembicFile::Find(parts, ".indices");
            this->numbers = file.ReadNumbers(NAlembicFile::Find(parts, ".vals"));
            this->indices = file.ReadNumbers(list);
            this->hasIndices = list != nullptr;
        }
        else
        {
            this->numbers = file.ReadNumbers(property);
        }
    }

    [[nodiscard]] quint32 Find(size_t corner, size_t point, size_t face, size_t valueCount) const
    {
        const size_t place = this->scope == "fvr" ? corner : this->scope == "uni" ? face
                                                         : this->scope == "con"   ? 0
                                                                                  : point;
        double index = static_cast<double>(place);
        if(this->hasIndices)
        {
            index = place < this->indices.size() ? this->indices[place] : -1;
        }
        return index >= 0 && index < static_cast<double>(valueCount) ? static_cast<quint32>(index) : NModelMesh::NONE;
    }
};

// Faces with a material of their own
struct NPart
{
    NAlembicFile::NObject object;
    int material = -1;
};

[[nodiscard]] NModelMeshPtr LoadMesh(const NAlembicFile& file, const NAlembicFile::NObject& object, const std::vector<NPart>& parts)
{
    const NProperties all = file.ReadProperties(object);
    const NProperty* const geometry = NAlembicFile::Find(all, ".geom");
    const NProperties properties = geometry == nullptr ? NProperties() : file.ReadProperties(*geometry);
    auto mesh = std::make_shared<NModelMesh>();
    mesh->points = Group<3>(file.ReadNumbers(NAlembicFile::Find(properties, "P")));
    const auto getPoint = [&mesh](double index)
    {
        if(!(index >= 0 && index < static_cast<double>(mesh->points.size())))
        {
            ThrowDamaged();
        }
        return static_cast<quint32>(index);
    };
    const NProperty* const lines = NAlembicFile::Find(properties, "nVertices");
    if(lines != nullptr) // curves, drawn from point to point
    {
        double first = 0;
        for(const double count : file.ReadNumbers(lines))
        {
            for(double step = 1; step < count; step++)
            {
                mesh->corners.push_back({ getPoint(first + step - 1) });
                mesh->corners.push_back({ getPoint(first + step) });
                mesh->EndFace();
            }
            first += count;
        }
        return mesh;
    }

    const std::vector<double> indices = file.ReadNumbers(NAlembicFile::Find(properties, ".faceIndices"));
    const std::vector<double> counts = file.ReadNumbers(NAlembicFile::Find(properties, ".faceCounts"));
    const NCornerValues coords(file, NAlembicFile::Find(properties, "uv"));
    const NCornerValues normals(file, NAlembicFile::Find(properties, "N"));
    mesh->coords = Group<2>(coords.numbers);
    mesh->normals = Group<3>(normals.numbers);
    const NProperty* const extras = NAlembicFile::Find(properties, ".arbGeomParams");
    for(const NProperty& extra : extras == nullptr ? NProperties() : file.ReadProperties(*extras))
    {
        if(NAlembicFile::GetDetail(extra.details, "interpretation") == "rgb" && NAlembicFile::GetDetail(extra.details, "geoScope") != "fvr" && !extra.isGroup)
        {
            std::vector<std::array<float, 3>> colors = Group<3>(file.ReadNumbers(&extra));
            mesh->colors = colors.size() == mesh->points.size() ? std::move(colors) : std::move(mesh->colors);
        }
    }
    size_t start = 0;
    for(size_t face = 0; face < counts.size(); face++)
    {
        const double count = counts[face];
        if(!(count >= 0 && count <= static_cast<double>(indices.size() - start)))
        {
            ThrowDamaged();
        }
        // The faces turn the other way than in other programs.
        const size_t end = start + static_cast<size_t>(count);
        for(size_t corner = end; corner > start; corner--)
        {
            const quint32 point = getPoint(indices[corner - 1]);
            mesh->corners.push_back({ point, coords.Find(corner - 1, point, face, mesh->coords.size()), normals.Find(corner - 1, point, face, mesh->normals.size()) });
        }
        mesh->faces.push_back({ end, -1 }); // also empty ones, because the parts count them
        start = end;
    }
    for(const NPart& part : parts)
    {
        const NProperties outer = file.ReadProperties(part.object);
        const NProperty* const group = NAlembicFile::Find(outer, ".faceset");
        const NProperties inner = group == nullptr ? NProperties() : file.ReadProperties(*group);
        for(const double face : file.ReadNumbers(NAlembicFile::Find(inner, ".faces")))
        {
            if(face >= 0 && face < static_cast<double>(mesh->faces.size()))
            {
                mesh->faces[static_cast<size_t>(face)].material = part.material;
            }
        }
    }
    size_t last = 0;
    std::erase_if(mesh->faces, [&last](const NModelMesh::NFace& face)
                  {
                      return face.end == std::exchange(last, face.end);
                  });
    return mesh;
}

[[nodiscard]] NModelPlace ReadPlace(const NAlembicFile& file, const NAlembicFile::NObject& object, NModelPlace place)
{
    enum NStep
    {
        SCALE,
        MOVE,
        TURN,
        MATRIX,
        TURN_X,
        TURN_Y,
        TURN_Z
    };
    static constexpr std::array<size_t, 7> SIZES{ 3, 3, 4, 16, 1, 1, 1 };
    const NProperties all = file.ReadProperties(object);
    const NProperty* const group = NAlembicFile::Find(all, ".xform");
    const NProperties properties = group == nullptr ? NProperties() : file.ReadProperties(*group);
    const std::vector<double> inherits = file.ReadNumbers(NAlembicFile::Find(properties, ".inherits"));
    if(!inherits.empty() && inherits.front() == 0)
    {
        place = NModelPlace();
    }
    const std::vector<double> values = file.ReadNumbers(NAlembicFile::Find(properties, ".vals"));
    size_t pos = 0;
    for(const double code : file.ReadNumbers(NAlembicFile::Find(properties, ".ops")))
    {
        const size_t kind = static_cast<size_t>(code) >> 4;
        if(kind >= SIZES.size() || SIZES[kind] > values.size() - pos)
        {
            ThrowDamaged();
        }
        const std::span<const double> numbers = std::span(values).subspan(pos, SIZES[kind]);
        pos += SIZES[kind];
        NModelPlace step;
        switch(static_cast<NStep>(kind))
        {
        case SCALE:
            step = NModelPlace::Scale(numbers[0], numbers[1], numbers[2]);
            break;
        case MOVE:
            step = NModelPlace::Move(numbers[0], numbers[1], numbers[2]);
            break;
        case TURN:
        {
            const double length = std::hypot(numbers[0], numbers[1], numbers[2]);
            const double half = numbers[3] * std::numbers::pi / 360;
            const double scale = length > 0 ? std::sin(half) / length : 0;
            step = NModelPlace::Turn(numbers[0] * scale, numbers[1] * scale, numbers[2] * scale, std::cos(half));
            break;
        }
        case MATRIX:
            std::ranges::copy(numbers, step.cells.begin());
            break;
        case TURN_X:
        case TURN_Y:
        case TURN_Z:
            step = NModelPlace::TurnAxis(static_cast<int>(kind) - TURN_X, numbers[0]);
            break;
        }
        place = place * step;
    }
    return place;
}

}

QStringList NAlembicFormat::GetSuffixes() const
{
    return { QStringLiteral("abc") };
}

bool NAlembicFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = file.Peek(0, NAlembicFile::MAGIC.size()) == NAlembicFile::MAGIC;
    return isMatch;
}

NArchiveReaderPtr NAlembicFormat::Open(const NFileReaderPtr& file) const
{
    const auto scene = std::make_shared<const NAlembicFile>(file);
    const std::vector<NAlembicFile::NObject>& objects = scene->GetObjects();
    auto reader = std::make_unique<NPackedReader>();
    NModelFiles files(*reader);
    const auto getKind = [](const NAlembicFile::NObject& object)
    {
        const QByteArray kind = NAlembicFile::GetDetail(object.details, "schema").split('_').value(1);
        return kind;
    };
    QHash<QByteArray, int> materials;
    QHash<size_t, std::vector<NPart>> parts;
    for(const NAlembicFile::NObject& object : objects)
    {
        if(getKind(object) == "FaceSet" && object.parent.has_value())
        {
            if(!materials.contains(object.name))
            {
                NModelMaterial material;
                material.name = QString::fromUtf8(object.name);
                materials.insert(object.name, files.AddMaterial(std::move(material)));
            }
            parts[*object.parent].push_back({ object, materials.value(object.name) });
        }
    }
    std::vector<NModelPlace> places;
    for(size_t number = 0; number < objects.size(); number++)
    {
        const NAlembicFile::NObject& object = objects[number];
        const QByteArray kind = getKind(object);
        const NModelPlace above = object.parent.has_value() ? places[*object.parent] : NModelPlace();
        places.push_back(kind == "Xform" ? ReadPlace(*scene, object, above) : above);
        if(kind == "PolyMesh" || kind == "SubD" || kind == "Curve")
        {
            files.AddMesh(QString::fromUtf8(object.name), [scene, object, list = parts.value(number)]
                          {
                              NModelMeshPtr mesh = LoadMesh(*scene, object, list);
                              return mesh;
                          },
                          places.back());
        }
    }
    files.Finish();
    return reader;
}

}
