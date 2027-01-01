#include "NObjSource.h"

#include "NArchiveError.h"

namespace NoAdZip
{

NObjSource::NObjSource(NModelMeshPtr mesh, const QString& name, const NModelPlace& place, QStringList materials)
    : mesh(std::move(mesh))
    , place(place)
    , normalPlace(place.Invert().Transpose())
    , isFlipped(place.GetDeterminant() < 0)
    , materials(std::move(materials))
{
    if(!this->materials.isEmpty())
    {
        this->text += "mtllib materials.mtl\n";
    }
    this->text += "o " + QString(name).simplified().toUtf8() + '\n';
}

size_t NObjSource::Read(quint8* out, size_t size)
{
    while(this->textPos == static_cast<size_t>(this->text.size()) && this->part != NPart::DONE)
    {
        this->text.clear();
        this->textPos = 0;
        Fill();
    }
    const size_t count = std::min(size, static_cast<size_t>(this->text.size()) - this->textPos);
    std::memcpy(out, this->text.constData() + this->textPos, count);
    this->textPos += count;
    return count;
}

void NObjSource::Fill()
{
    constexpr size_t STEP = 4096;
    size_t total = 0;
    void (NObjSource::*add)(size_t) = nullptr;
    NPart following = NPart::DONE;
    switch(this->part)
    {
    case NPart::POINTS:
        total = this->mesh->points.size();
        add = &NObjSource::AddPoint;
        following = NPart::COORDS;
        break;
    case NPart::COORDS:
        total = this->mesh->coords.size();
        add = nullptr;
        following = NPart::NORMALS;
        break;
    case NPart::NORMALS:
        total = this->mesh->normals.size();
        add = &NObjSource::AddNormal;
        following = NPart::FACES;
        break;
    case NPart::FACES:
        total = this->mesh->faces.size();
        add = &NObjSource::AddFace;
        break;
    case NPart::DONE:
        return;
    }
    const size_t end = std::min(this->next + STEP, total);
    for(; this->next < end; this->next++)
    {
        if(add != nullptr)
        {
            (this->*add)(this->next);
        }
        else
        {
            const std::array<float, 2>& coord = this->mesh->coords[this->next];
            this->text += "vt";
            AddNumbers(std::array<double, 2>{ coord[0], coord[1] });
            this->text += '\n';
        }
    }
    if(this->next == total)
    {
        this->part = following;
        this->next = 0;
    }
}

void NObjSource::AddNumbers(std::span<const double> numbers)
{
    constexpr size_t MAX_DIGITS = 32;
    for(const double number : numbers)
    {
        const float value = static_cast<float>(number);
        std::array<char, MAX_DIGITS> digits{};
        const std::to_chars_result result = std::to_chars(digits.data(), digits.data() + digits.size(), std::isfinite(value) ? value : 0.0F);
        this->text += ' ';
        this->text.append(digits.data(), result.ptr - digits.data());
    }
}

void NObjSource::AddNumber(quint32 number)
{
    constexpr size_t MAX_DIGITS = 16;
    std::array<char, MAX_DIGITS> digits{};
    const std::to_chars_result result = std::to_chars(digits.data(), digits.data() + digits.size(), quint64{ number } + 1);
    this->text.append(digits.data(), result.ptr - digits.data());
}

void NObjSource::AddPoint(size_t index)
{
    const std::array<float, 3>& point = this->mesh->points[index];
    this->text += 'v';
    AddNumbers(this->place.MapPoint(point[0], point[1], point[2]));
    if(index < this->mesh->colors.size())
    {
        const std::array<float, 3>& color = this->mesh->colors[index];
        AddNumbers(std::array<double, 3>{ color[0], color[1], color[2] });
    }
    this->text += '\n';
}

void NObjSource::AddNormal(size_t index)
{
    const std::array<float, 3>& normal = this->mesh->normals[index];
    std::array<double, 3> mapped = this->normalPlace.MapPoint(normal[0], normal[1], normal[2]);
    const std::array<double, 3> origin = this->normalPlace.MapPoint(0, 0, 0);
    double length = 0;
    for(size_t axis = 0; axis < mapped.size(); axis++)
    {
        mapped[axis] -= origin[axis];
        length += mapped[axis] * mapped[axis];
    }
    if(this->place != NModelPlace() && length > 0)
    {
        for(double& value : mapped)
        {
            value /= std::sqrt(length);
        }
    }
    this->text += "vn";
    AddNumbers(mapped);
    this->text += '\n';
}

void NObjSource::AddFace(size_t index)
{
    constexpr std::array KINDS{ 'p', 'l' };
    const NModelMesh::NFace& face = this->mesh->faces[index];
    const size_t start = index == 0 ? 0 : this->mesh->faces[index - 1].end;
    if(face.end <= start || face.end > this->mesh->corners.size())
    {
        ThrowDamaged();
    }
    if(face.material != this->material && face.material >= 0 && face.material < this->materials.size())
    {
        this->text += "usemtl " + this->materials.at(face.material).toUtf8() + '\n';
    }
    this->material = face.material;

    const size_t count = face.end - start;
    this->text += count <= KINDS.size() ? KINDS[count - 1] : 'f';
    for(size_t step = 0; step < count; step++)
    {
        const NModelMesh::NCorner& corner = this->mesh->corners[this->isFlipped ? face.end - 1 - step : start + step];
        if(corner.point >= this->mesh->points.size())
        {
            ThrowDamaged();
        }
        const bool hasCoord = corner.coord < this->mesh->coords.size();
        const bool hasNormal = corner.normal < this->mesh->normals.size() && count > KINDS.size();
        this->text += ' ';
        AddNumber(corner.point);
        if(hasCoord || hasNormal)
        {
            this->text += '/';
        }
        if(hasCoord)
        {
            AddNumber(corner.coord);
        }
        if(hasNormal)
        {
            this->text += '/';
            AddNumber(corner.normal);
        }
    }
    this->text += '\n';
}

}
