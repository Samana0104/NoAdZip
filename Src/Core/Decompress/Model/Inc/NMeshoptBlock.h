#pragma once

#include <QtTypes>

namespace NoAdZip
{

// The packed vertices and indices of meshoptimizer, which glTF calls EXT_meshopt_compression, or KHR_meshopt_compression for the newer one. All of them throw DAMAGED for data that is not valid.
class NMeshoptBlock final
{
public:
    NMeshoptBlock() = delete;

    // Returns count * stride bytes. The caller limits that size.
    [[nodiscard]] static std::vector<quint8> DecodeVertices(std::span<const quint8> packed, size_t count, size_t stride);
    // Three corners for each triangle
    [[nodiscard]] static std::vector<quint32> DecodeTriangles(std::span<const quint8> packed, size_t indexCount);
    [[nodiscard]] static std::vector<quint32> DecodeIndices(std::span<const quint8> packed, size_t indexCount);

    // Turns directions of two numbers into three. stride: 4 or 8
    static void ApplyOctahedron(std::span<quint8> vertices, size_t stride);
    // Turns a brightness and two color differences into red, green, and blue. stride: 4 or 8
    static void ApplyColor(std::span<quint8> vertices, size_t stride);
    // Turns numbers with an exponent of 8 bits into floats.
    static void ApplyExponent(std::span<quint8> vertices);
};

}
