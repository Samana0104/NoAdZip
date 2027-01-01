#pragma once

#include <QtTypes>

namespace NoAdZip
{

struct NDracoAttribute
{
    enum class NKind : quint8
    {
        POSITION,
        NORMAL,
        COLOR,
        TEXTURE,
        OTHER
    };

    quint32 id = 0;
    NKind kind = NKind::OTHER;
    size_t width = 0; // numbers in one value
    std::vector<float> values;
    std::vector<quint32> corners; // the value of each corner of the triangles
};

// The packed triangles of Draco, version 2.2, which glTF uses too
class NDracoBlock final
{
public:
    NDracoBlock() = delete;

    [[nodiscard]] static bool IsMatch(std::span<const quint8> head);
    // Three corners for each triangle. Throws DAMAGED, UNSUPPORTED, or TOO_LARGE.
    [[nodiscard]] static std::vector<NDracoAttribute> Decode(std::span<const quint8> data);
};

}
