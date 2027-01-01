#pragma once

#include <QtTypes>

namespace NoAdZip
{

// A curve of straight lines between points, which is how almost all files of Vorbis store the loudness of a spectrum. Each point
// is stored as the distance to the line between two points that come before it in the list.
class NVorbisLines final
{
public:
    static constexpr int MAX_HEIGHT_COUNT = 256; // if none is left out

    // places: of the points, starting with 0 and the end. No place can be there twice.
    // step: 1 to 4, how many heights are left out between two that can be used
    NVorbisLines(std::vector<size_t> places, size_t step);

    // Draws the curve that the numbers of all points stand for.
    void Draw(std::span<const int> numbers, std::span<float> curve) const;
    // Finds the numbers for these heights. Points that are not further away from their line than that get a 0.
    [[nodiscard]] std::vector<int> FindNumbers(std::span<const int> heights, int tolerance) const;

    [[nodiscard]] static bool AreDifferent(std::span<const size_t> places);
    [[nodiscard]] const std::vector<size_t>& GetPlaces() const;
    // How many heights a point can have, and the bits for the first two points
    [[nodiscard]] int GetHeightCount() const;
    [[nodiscard]] unsigned GetHeightBits() const;
    // What the heights stand for, if none is left out
    [[nodiscard]] static const std::array<float, 256>& GetValues();

private:
    // How far a point can go from its line
    struct NRoom
    {
        int line = 0;
        int above = 0;
        int below = 0;
        int both = 0; // Up to here, numbers go to both sides in turn.
    };

    [[nodiscard]] NRoom GetRoom(size_t index, std::span<const int> heights) const;
    static void DrawLine(size_t start, int startHeight, size_t end, int endHeight, std::span<float> curve);

    std::vector<size_t> places;
    int step;
    std::vector<size_t> order;
    std::vector<std::pair<size_t, size_t>> neighbors; // of each point behind the first two
};

}
