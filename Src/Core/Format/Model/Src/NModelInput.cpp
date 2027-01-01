#include "NModelInput.h"

#include <QFileInfo>
#include <QSet>

#include "NArchiveError.h"
#include "NNameDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr QLatin1StringView MESHES{ "meshes" };
constexpr QLatin1StringView MATERIALS{ "materials" };
constexpr QLatin1StringView TEXTURES{ "textures" };
constexpr size_t CORNERS = 3;

using NVector = std::array<float, 3>;

[[nodiscard]] NVector Subtract(const NVector& first, const NVector& second)
{
    return { first[0] - second[0], first[1] - second[1], first[2] - second[2] };
}

// The words of a line
class NLine final
{
public:
    explicit NLine(std::string_view text)
        : left(text)
    {
    }

    [[nodiscard]] std::string_view Take()
    {
        constexpr std::string_view SPACES = " \t\r";
        this->left.remove_prefix(std::min(this->left.find_first_not_of(SPACES), this->left.size()));
        const size_t size = std::min(this->left.find_first_of(SPACES), this->left.size());
        const std::string_view word = this->left.substr(0, size);
        this->left.remove_prefix(size);
        return word;
    }

    [[nodiscard]] std::optional<float> TakeNumber()
    {
        std::string_view word = Take();
        word.remove_prefix(word.starts_with('+') ? 1 : 0);
        float number = 0;
        const std::from_chars_result result = std::from_chars(word.data(), word.data() + word.size(), number);
        const bool isNumber = result.ec == std::errc() || result.ec == std::errc::result_out_of_range;
        constexpr float MAX_NUMBER = 1e18F; // The square of a larger one is not a number any more.
        if(!(std::abs(number) <= MAX_NUMBER))
        {
            ThrowDamaged();
        }
        return isNumber && !word.empty() ? std::optional(number) : std::nullopt;
    }

    // Everything up to the end of the line
    [[nodiscard]] QString TakeRest()
    {
        const QString rest = NNameDecoder::Decode(QByteArray(this->left.data(), static_cast<qsizetype>(this->left.size()))).trimmed();
        return rest;
    }

private:
    std::string_view left;
};

void ForEachLine(const QByteArray& text, const std::function<void(NLine line)>& use)
{
    std::string_view left(text.constData(), static_cast<size_t>(text.size()));
    while(!left.empty())
    {
        const size_t size = std::min(left.find('\n'), left.size());
        use(NLine(left.substr(0, size)));
        left.remove_prefix(std::min(size + 1, left.size()));
    }
}

[[nodiscard]] QByteArray GetMimeType(const QByteArray& data)
{
    QByteArray type;
    if(data.startsWith("\x89PNG"))
    {
        type = QByteArrayLiteral("image/png");
    }
    else if(data.startsWith("\xFF\xD8\xFF"))
    {
        type = QByteArrayLiteral("image/jpeg");
    }
    return type;
}

// Counts the numbers of an OBJ file, which start at 1. Negative ones count from the last one.
[[nodiscard]] quint32 ReadIndex(std::string_view text, size_t count)
{
    qint64 number = 0;
    const std::from_chars_result result = std::from_chars(text.data(), text.data() + text.size(), number);
    const qint64 index = number < 0 ? static_cast<qint64>(count) + number : number - 1;
    if(result.ec != std::errc() || index < 0 || index >= static_cast<qint64>(count))
    {
        ThrowDamaged();
    }
    return static_cast<quint32>(index);
}

// The points of one thing in a file. Things use the same list of points there, but get their own ones here.
class NObjectBuilder final
{
public:
    NModelMesh all; // the points of the whole file

    void AddFace(NLine& line, int material)
    {
        for(std::string_view word = line.Take(); !word.empty(); word = line.Take())
        {
            const size_t first = std::min(word.find('/'), word.size());
            const size_t second = std::min(word.find('/', std::min(first + 1, word.size())), word.size());
            const std::string_view coord = first < word.size() ? word.substr(first + 1, second - first - 1) : std::string_view();
            const std::string_view normal = second < word.size() ? word.substr(second + 1) : std::string_view();
            NModelMesh::NCorner corner;
            const quint32 point = ReadIndex(word.substr(0, first), this->all.points.size());
            corner.point = Take(this->points, point, this->all.points, this->mesh.points);
            if(corner.point >= this->mesh.colors.size() && !this->all.colors.empty())
            {
                this->mesh.colors.resize(corner.point, NVector{ 1, 1, 1 });
                this->mesh.colors.push_back(point < this->all.colors.size() ? this->all.colors[point] : NVector{ 1, 1, 1 });
            }
            if(!coord.empty())
            {
                corner.coord = Take(this->coords, ReadIndex(coord, this->all.coords.size()), this->all.coords, this->mesh.coords);
            }
            if(!normal.empty())
            {
                corner.normal = Take(this->normals, ReadIndex(normal, this->all.normals.size()), this->all.normals, this->mesh.normals);
            }
            this->mesh.corners.push_back(corner);
        }
        this->mesh.EndFace(material);
    }

    [[nodiscard]] NModelMesh Finish()
    {
        this->points.clear();
        this->coords.clear();
        this->normals.clear();
        return std::exchange(this->mesh, {});
    }

private:
    template <typename TItem>
    [[nodiscard]] static quint32 Take(std::vector<quint32>& known, quint32 index, const std::vector<TItem>& from, std::vector<TItem>& to)
    {
        if(known.size() < from.size())
        {
            known.resize(from.size(), NModelMesh::NONE);
        }
        if(known[index] == NModelMesh::NONE)
        {
            known[index] = static_cast<quint32>(to.size());
            to.push_back(from[index]);
        }
        return known[index];
    }

    NModelMesh mesh;
    std::vector<quint32> points; // number in the file -> number in the mesh
    std::vector<quint32> coords;
    std::vector<quint32> normals;
};

}

void NModelInput::NPart::MakeNormals()
{
    if(!this->normals.empty())
    {
        return;
    }
    // Points at the same place belong together, also if they have different places in the picture.
    std::map<NVector, NVector> sums;
    for(size_t start = 0; start + CORNERS <= this->triangles.size(); start += CORNERS)
    {
        const NVector& first = this->points[this->triangles[start]];
        const NVector along = Subtract(this->points[this->triangles[start + 1]], first);
        const NVector across = Subtract(this->points[this->triangles[start + 2]], first);
        const NVector direction{ along[1] * across[2] - along[2] * across[1], along[2] * across[0] - along[0] * across[2], along[0] * across[1] - along[1] * across[0] };
        for(size_t corner = 0; corner < CORNERS; corner++)
        {
            NVector& sum = sums[this->points[this->triangles[start + corner]]];
            sum = { sum[0] + direction[0], sum[1] + direction[1], sum[2] + direction[2] };
        }
    }
    for(const NVector& point : this->points)
    {
        const NVector& sum = sums[point];
        const float length = std::sqrt(sum[0] * sum[0] + sum[1] * sum[1] + sum[2] * sum[2]);
        this->normals.push_back(length > 0 ? NVector{ sum[0] / length, sum[1] / length, sum[2] / length } : NVector{ 0, 0, 1 });
    }
}

NModelInput::NModelInput(const NPackJob& job, const NPackInput& input, bool isMirrored)
{
    ReadImages(job, input);
    for(const NPackItem& item : job.GetFiles(MATERIALS))
    {
        ReadMaterials(input.Read(item));
    }
    for(const NPackItem& item : job.GetFiles(MESHES))
    {
        ReadMeshes(QFileInfo(item.path).completeBaseName(), input.Read(item));
    }
    if(this->meshes.empty())
    {
        throw NArchiveError(NArchiveErrorKind::EMPTY_SLOT, MESHES);
    }
    for(NMesh& mesh : this->meshes)
    {
        if(isMirrored)
        {
            Mirror(mesh.shape);
        }
    }
}

QList<NPackSlot> NModelInput::GetSlots()
{
    QList<NPackSlot> places{ { MESHES, NSlotKind::FILES, { QStringLiteral("*.obj") }, true, {}, {} } };
    places.push_back({ MATERIALS, NSlotKind::FILES, { QStringLiteral("*.mtl") }, false, {}, {} });
    QStringList pictures;
    for(const char* const suffix : { "png", "jpg", "jpeg", "bmp", "tga", "dds", "gif", "tif", "tiff", "webp", "ktx", "ktx2", "pcx", "psd", "hdr", "exr" })
    {
        pictures.push_back(QStringLiteral("*.") + QLatin1StringView(suffix));
    }
    places.push_back({ TEXTURES, NSlotKind::FILES, pictures, false, {}, {} });
    return places;
}

const std::vector<NModelInput::NMesh>& NModelInput::GetMeshes() const
{
    return this->meshes;
}

const std::vector<NModelInput::NMaterial>& NModelInput::GetMaterials() const
{
    return this->materials;
}

std::vector<NModelInput::NMaterial> NModelInput::GetAllMaterials() const
{
    std::vector<NMaterial> all = this->materials;
    const bool isNeeded = std::ranges::any_of(this->meshes, [](const NMesh& mesh)
                                              {
                                                  return std::ranges::find(mesh.shape.faces, NONE, &NModelMesh::NFace::material) != mesh.shape.faces.end();
                                              });
    if(isNeeded || all.empty())
    {
        all.push_back({ QStringLiteral("default"), { 0.8, 0.8, 0.8 }, 1, NONE });
    }
    return all;
}

size_t NModelInput::GetMaterialNumber(int material) const
{
    return material == NONE ? this->materials.size() : static_cast<size_t>(material);
}

const std::vector<NModelInput::NImage>& NModelInput::GetImages() const
{
    return this->images;
}

QStringList NModelInput::WriteImages(NFileWriter& out) const
{
    QStringList names;
    for(const NImage& image : this->images)
    {
        NFileWriter& file = out.AddNeighbor(image.name);
        file.Write(image.data);
        names.push_back(QFileInfo(file.GetPath()).fileName());
    }
    return names;
}

QString NModelInput::GetImageName(const NMaterial& material, const QStringList& names)
{
    return material.image == NONE ? QString() : names[material.image];
}

void NModelInput::CheckImages() const
{
    for(const NMaterial& material : this->materials)
    {
        if(material.image != NONE && this->images[static_cast<size_t>(material.image)].mimeType.isEmpty())
        {
            ThrowUnsupported(this->images[static_cast<size_t>(material.image)].name);
        }
    }
}

void NModelInput::Mirror(NModelMesh& mesh)
{
    for(std::vector<NVector>* const vectors : { &mesh.points, &mesh.normals })
    {
        for(NVector& vector : *vectors)
        {
            vector[2] = -vector[2];
        }
    }
    // Otherwise the faces would be inside out. The first corner stays, so they are cut in the same way.
    size_t start = 0;
    for(const NModelMesh::NFace& face : mesh.faces)
    {
        std::reverse(mesh.corners.begin() + static_cast<ptrdiff_t>(start) + 1, mesh.corners.begin() + static_cast<ptrdiff_t>(face.end));
        start = face.end;
    }
}

void NModelInput::ForEachTriangle(const NModelMesh& mesh, const NUseTriangle& use)
{
    size_t start = 0;
    for(const NModelMesh::NFace& face : mesh.faces)
    {
        for(size_t corner = start + 2; corner < face.end; corner++)
        {
            use({ mesh.corners[start], mesh.corners[corner - 1], mesh.corners[corner] }, face.material);
        }
        start = face.end;
    }
}

std::vector<NModelInput::NPart> NModelInput::MakeParts(const NModelMesh& mesh)
{
    std::vector<NPart> parts = MakeParts(mesh, NLimits());
    return parts;
}

std::vector<NModelInput::NPart> NModelInput::MakeParts(const NModelMesh& mesh, const NLimits& limits)
{
    struct NOpen
    {
        size_t part = 0;
        std::map<std::array<quint32, 3>, quint32> known; // corner -> point of the part
        bool hasCoords = false;
        bool hasNormals = true;
    };
    std::vector<NPart> parts;
    std::map<int, NOpen> open; // by the material
    const auto finish = [&parts](const NOpen& state)
    {
        NPart& part = parts[state.part];
        if(!state.hasCoords)
        {
            part.coords.clear();
        }
        if(!state.hasNormals)
        {
            part.normals.clear();
        }
    };
    size_t start = 0;
    for(const NModelMesh::NFace& face : mesh.faces)
    {
        const size_t count = face.end - start;
        const size_t first = std::exchange(start, face.end);
        if(count < CORNERS)
        {
            continue;
        }
        const auto place = open.find(face.material);
        const NPart* const last = place == open.end() ? nullptr : &parts[place->second.part];
        const bool isFull = last != nullptr && (last->points.size() + count > limits.points || last->triangles.size() / CORNERS + count > limits.triangles);
        if(isFull)
        {
            finish(place->second);
        }
        if(place == open.end() || isFull)
        {
            NOpen state;
            state.part = parts.size();
            open.insert_or_assign(face.material, std::move(state));
            parts.emplace_back();
            parts.back().material = face.material;
        }
        NOpen& state = open.at(face.material);
        NPart& part = parts[state.part];
        std::vector<quint32> numbers;
        for(size_t index = first; index < face.end; index++)
        {
            const NModelMesh::NCorner& corner = mesh.corners[index];
            const auto [known, isNew] = state.known.try_emplace({ corner.point, corner.coord, corner.normal }, static_cast<quint32>(part.points.size()));
            if(isNew)
            {
                const bool hasCoord = corner.coord < mesh.coords.size();
                const bool hasNormal = corner.normal < mesh.normals.size();
                part.points.push_back(mesh.points[corner.point]);
                part.coords.push_back(hasCoord ? mesh.coords[corner.coord] : std::array<float, 2>{});
                part.normals.push_back(hasNormal ? mesh.normals[corner.normal] : NVector{});
                if(!mesh.colors.empty())
                {
                    part.colors.push_back(mesh.colors[corner.point]);
                }
                state.hasCoords = state.hasCoords || hasCoord;
                state.hasNormals = state.hasNormals && hasNormal;
            }
            numbers.push_back(known->second);
        }
        for(size_t corner = 2; corner < numbers.size(); corner++)
        {
            part.triangles.insert(part.triangles.end(), { numbers[0], numbers[corner - 1], numbers[corner] });
        }
    }
    for(const auto& [material, state] : open)
    {
        finish(state);
    }
    return parts;
}

std::vector<std::pair<QString, NModelInput::NPart>> NModelInput::MakeAllParts() const
{
    std::vector<std::pair<QString, NPart>> all = MakeAllParts(NLimits());
    return all;
}

std::vector<std::pair<QString, NModelInput::NPart>> NModelInput::MakeAllParts(const NLimits& limits) const
{
    std::vector<std::pair<QString, NPart>> all;
    for(const NMesh& mesh : this->meshes)
    {
        for(NPart& part : MakeParts(mesh.shape, limits))
        {
            all.emplace_back(mesh.name, std::move(part));
        }
    }
    if(all.empty())
    {
        ThrowUnsupported(this->meshes.front().name); // only lines
    }
    return all;
}

void NModelInput::ReadImages(const NPackJob& job, const NPackInput& input)
{
    QSet<QString> used;
    for(const NPackItem& item : job.GetFiles(TEXTURES))
    {
        const QString name = item.path.section(QLatin1Char('/'), -1);
        const QString stem = QFileInfo(name).completeBaseName();
        const QString suffix = QFileInfo(name).suffix();
        QString unique = name;
        for(int number = 2; used.contains(unique.toLower()); number++)
        {
            unique = QStringLiteral("%1-%2.%3").arg(stem).arg(number).arg(suffix);
        }
        used.insert(unique.toLower());
        const QByteArray data = input.Read(item);
        this->images.push_back({ unique, data, GetMimeType(data) });
    }
}

void NModelInput::ReadMaterials(const QByteArray& text)
{
    int current = NONE;
    ForEachLine(text, [this, &current](NLine line)
                {
                    const std::string_view word = line.Take();
                    if(word == "newmtl")
                    {
                        current = FindMaterial(line.TakeRest());
                        return;
                    }
                    if(current == NONE)
                    {
                        return;
                    }
                    NMaterial& material = this->materials[static_cast<size_t>(current)];
                    if(word == "Kd")
                    {
                        for(double& value : material.color)
                        {
                            value = std::clamp<double>(line.TakeNumber().value_or(static_cast<float>(value)), 0, 1);
                        }
                    }
                    else if(word == "d" || word == "Tr")
                    {
                        const double value = std::clamp<double>(line.TakeNumber().value_or(1.0F), 0, 1);
                        material.alpha = word == "d" ? value : 1 - value;
                    }
                    else if(word == "map_Kd")
                    {
                        // There can be settings in front of the name.
                        const QString path = line.TakeRest().replace(QLatin1Char('\\'), QLatin1Char('/'));
                        const QString name = path.section(QLatin1Char('/'), -1);
                        const auto found = std::ranges::find_if(this->images, [&name](const NImage& image)
                                                                {
                                                                    return name.compare(image.name, Qt::CaseInsensitive) == 0 || name.endsWith(QLatin1Char(' ') + image.name, Qt::CaseInsensitive);
                                                                });
                        material.image = found == this->images.end() ? NONE : static_cast<int>(found - this->images.begin());
                    }
                });
}

void NModelInput::ReadMeshes(const QString& name, const QByteArray& text)
{
    NObjectBuilder builder;
    QString current;
    int material = NONE;
    std::vector<NMesh> found;
    const auto finish = [&found, &builder, &current, &name]
    {
        NModelMesh mesh = builder.Finish();
        if(!mesh.faces.empty())
        {
            found.push_back({ current.isEmpty() ? name : current, std::move(mesh) });
        }
    };
    ForEachLine(text, [&](NLine line)
                {
                    const std::string_view word = line.Take();
                    if(word == "v")
                    {
                        const std::array<std::optional<float>, 7> numbers{ line.TakeNumber(), line.TakeNumber(), line.TakeNumber(), line.TakeNumber(), line.TakeNumber(), line.TakeNumber(), line.TakeNumber() };
                        builder.all.points.push_back({ numbers[0].value_or(0.0F), numbers[1].value_or(0.0F), numbers[2].value_or(0.0F) });
                        if(numbers[5] && !numbers[6])
                        {
                            // Colors behind the place
                            builder.all.colors.resize(builder.all.points.size() - 1, NVector{ 1, 1, 1 });
                            builder.all.colors.push_back({ *numbers[3], *numbers[4], *numbers[5] });
                        }
                    }
                    else if(word == "vt")
                    {
                        const float across = line.TakeNumber().value_or(0.0F);
                        builder.all.coords.push_back({ across, line.TakeNumber().value_or(0.0F) });
                    }
                    else if(word == "vn")
                    {
                        const float x = line.TakeNumber().value_or(0.0F);
                        const float y = line.TakeNumber().value_or(0.0F);
                        builder.all.normals.push_back({ x, y, line.TakeNumber().value_or(0.0F) });
                    }
                    else if(word == "f" || word == "l" || word == "p")
                    {
                        builder.AddFace(line, material);
                    }
                    else if(word == "usemtl")
                    {
                        material = FindMaterial(line.TakeRest());
                    }
                    else if(word == "o")
                    {
                        finish();
                        current = line.TakeRest();
                    }
                });
    finish();
    if(found.size() == 1)
    {
        found.front().name = name; // The name of the file says more.
    }
    std::ranges::move(found, std::back_inserter(this->meshes));
}

int NModelInput::FindMaterial(const QString& name)
{
    const auto found = std::ranges::find(this->materials, name, &NMaterial::name);
    const int number = static_cast<int>(found - this->materials.begin());
    if(found == this->materials.end())
    {
        NMaterial material;
        material.name = name;
        this->materials.push_back(material);
    }
    return number;
}

}
