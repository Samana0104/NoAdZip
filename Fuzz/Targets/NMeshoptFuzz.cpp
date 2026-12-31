#include "NArchiveError.h"
#include "NFuzzInput.h"
#include "NMeshoptBlock.h"

using namespace NoAdZip;

// First byte: what is packed. Second byte: the size of a vertex. Third byte: how many there are
extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    constexpr size_t SETTINGS_SIZE = 3;
    constexpr size_t STRIDE_STEP = 4;
    constexpr size_t STRIDE_COUNT = 64;
    constexpr quint8 KIND_COUNT = 3;
    constexpr size_t CORNER_COUNT = 3; // whole triangles
    if(size < SETTINGS_SIZE)
    {
        return 0;
    }
    const std::span<const quint8> packed(data + SETTINGS_SIZE, size - SETTINGS_SIZE);
    const size_t stride = (data[1] % STRIDE_COUNT + 1) * STRIDE_STEP;
    const size_t count = data[2] * CORNER_COUNT;
    try
    {
        switch(data[0] % KIND_COUNT)
        {
        case 0:
        {
            std::vector<quint8> vertices = NMeshoptBlock::DecodeVertices(packed, count, stride);
            NMeshoptBlock::ApplyExponent(vertices);
            if(stride == STRIDE_STEP || stride == STRIDE_STEP * 2)
            {
                NMeshoptBlock::ApplyOctahedron(vertices, stride);
                NMeshoptBlock::ApplyColor(vertices, stride);
            }
            break;
        }
        case 1:
        {
            [[maybe_unused]] const std::vector<quint32> triangles = NMeshoptBlock::DecodeTriangles(packed, count);
            break;
        }
        default:
        {
            [[maybe_unused]] const std::vector<quint32> indices = NMeshoptBlock::DecodeIndices(packed, count);
            break;
        }
        }
    }
    catch(const NArchiveError&)
    {
        // The usual end for made-up data
    }
    return 0;
}
