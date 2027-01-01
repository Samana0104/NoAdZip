#include "NModelSkin.h"

#include "NArchiveError.h"

namespace NoAdZip
{

NModelSkin::NModelSkin(const NModelInput& model)
{
    constexpr quint32 ALIGNMENT = 4;
    std::vector<NPixels> pictures;
    std::map<int, NArea> known; // several materials can have the same picture
    for(const NModelInput::NMaterial& material : model.GetAllMaterials())
    {
        const auto place = known.find(material.image);
        if(material.image != NModelInput::NONE && place != known.end())
        {
            this->areas.push_back(place->second);
            continue;
        }
        NPixels picture = MakePicture(model, material);
        const NArea area{ this->pixels.height, picture.width, picture.height };
        this->pixels.width = std::max(this->pixels.width, (picture.width + ALIGNMENT - 1) / ALIGNMENT * ALIGNMENT);
        this->pixels.height += picture.height;
        this->areas.push_back(area);
        known.insert({ material.image, area });
        pictures.push_back(std::move(picture));
    }
    this->pixels.data.reserve(size_t{ this->pixels.width } * this->pixels.height * NPngImage::PIXEL_SIZE);
    for(const NPixels& picture : pictures)
    {
        const size_t rowSize = picture.width * NPngImage::PIXEL_SIZE;
        for(size_t row = 0; row < picture.height; row++)
        {
            const std::span<const quint8> line = std::span(picture.data).subspan(row * rowSize, rowSize);
            this->pixels.data.insert(this->pixels.data.end(), line.begin(), line.end());
            for(quint32 x = picture.width; x < this->pixels.width; x++)
            {
                const std::span<const quint8> last = line.last(NPngImage::PIXEL_SIZE);
                this->pixels.data.insert(this->pixels.data.end(), last.begin(), last.end());
            }
        }
    }
}

const NPixels& NModelSkin::GetPixels() const
{
    return this->pixels;
}

NModelSkin::NPlaces NModelSkin::MapFace(const NModelMesh& shape, const std::array<NModelMesh::NCorner, 3>& corners, size_t material) const
{
    const NArea& area = this->areas[material];
    NPlaces places = GetCoords(shape, corners);
    for(std::array<double, 2>& place : places)
    {
        place = { place[0] * area.width, area.top + place[1] * area.height };
    }
    return places;
}

NPixels NModelSkin::MakePicture(const NModelInput& model, const NModelInput::NMaterial& material)
{
    constexpr quint32 SIDE = 16;
    constexpr double WHITE = 255;
    NPixels picture{ SIDE, SIDE, {} };
    if(material.image != NModelInput::NONE)
    {
        const NModelInput::NImage& image = model.GetImages()[static_cast<size_t>(material.image)];
        std::optional<NPixels> found = NPngImage::Read(image.data);
        if(!found.has_value())
        {
            ThrowUnsupported(image.name + QStringLiteral(" (PNG)"));
        }
        picture = std::move(*found);
    }
    else
    {
        for(quint32 pixel = 0; pixel < SIDE * SIDE; pixel++)
        {
            for(const double channel : { material.color[0], material.color[1], material.color[2], 1.0 })
            {
                picture.data.push_back(static_cast<quint8>(std::lround(channel * WHITE)));
            }
        }
    }
    return picture;
}

NModelSkin::NPlaces NModelSkin::GetCoords(const NModelMesh& shape, const std::array<NModelMesh::NCorner, 3>& corners)
{
    NPlaces places{};
    for(size_t corner = 0; corner < corners.size(); corner++)
    {
        if(corners[corner].coord < shape.coords.size())
        {
            const std::array<float, 2>& coord = shape.coords[corners[corner].coord];
            places[corner] = { coord[0], 1 - double{ coord[1] } };
        }
    }
    for(size_t axis = 0; axis < 2; axis++)
    {
        constexpr double NEARLY = 1e-4;
        const double least = std::min({ places[0][axis], places[1][axis], places[2][axis] });
        const double most = std::max({ places[0][axis], places[1][axis], places[2][axis] });
        const double shift = least >= -NEARLY && most <= 1 + NEARLY ? 0 : std::floor(least);
        for(std::array<double, 2>& place : places)
        {
            place[axis] = std::clamp(std::isfinite(place[axis]) ? place[axis] - shift : 0, 0.0, 1.0);
        }
    }
    return places;
}

}
