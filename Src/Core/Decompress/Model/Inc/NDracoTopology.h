#pragma once

#include "NDracoInput.h"

namespace NoAdZip
{

// Which triangles of a Draco mesh share their edges. Each triangle has three corners, and the number of a corner is three times the one of
// its triangle, plus 0 to 2.
class NDracoTopology final
{
public:
    static constexpr int NONE = -1;

    // The corners of one group of attributes. Where a texture has a seam, one point of the shape has several values.
    struct NTable
    {
        std::vector<int> vertices;      // of each corner
        std::vector<int> leftCorners;   // of each vertex
        std::vector<bool> seams;        // for each corner, if the edge across from it splits the attribute. Empty for the shape itself.
        std::vector<bool> seamVertices; // of the shape
    };

    // The order in which the values of an attribute are stored
    struct NOrder
    {
        std::vector<int> corners; // of each value
        std::vector<int> values;  // of each vertex of the table
    };

    // Reads the connections (EdgeBreaker).
    explicit NDracoTopology(NDracoInput& input);

    [[nodiscard]] size_t GetCornerCount() const;
    [[nodiscard]] size_t GetSeamTableCount() const;
    // table: 0 for the shape, or 1 and more for the seams of an attribute
    [[nodiscard]] const NTable& GetTable(size_t table) const;
    [[nodiscard]] NOrder MakeOrder(size_t table, bool isByDegree) const;

    [[nodiscard]] static int Next(int corner);
    [[nodiscard]] static int Previous(int corner);
    [[nodiscard]] int Opposite(const NTable& table, int corner) const;
    [[nodiscard]] int SwingLeft(const NTable& table, int corner) const;
    [[nodiscard]] int SwingRight(const NTable& table, int corner) const;

private:
    enum class NSymbol
    {
        CENTER,
        SPLIT,
        LEFT,
        RIGHT,
        END
    };

    struct NSplit
    {
        quint32 source = 0;
        quint32 target = 0;
        bool isRight = false;
    };

    class NSymbols;
    class NOrderMaker;

    void ReadSplits(NDracoInput& input);
    // Adds the triangle of one symbol.
    void AddFace(NSymbol symbol, quint32 number, quint32 symbolCount, NSymbols& symbols);
    void AddStartFace(int corner);
    void ReadSeams(std::span<NDracoFlags> flags);
    void NumberVertices(NTable& table) const;

    [[nodiscard]] int AddVertex();
    void Connect(int first, int second);
    void SetVertex(int corner, int vertex);
    [[nodiscard]] int GetOpposite(int corner) const;

    std::vector<int> opposites;
    std::vector<NTable> tables = std::vector<NTable>(1);
    std::vector<int> active; // corners with an open edge across from them
    std::vector<NSplit> splits;
    std::map<quint32, int> splitCorners;
    int vertexCount = 0;
    int maxVertices = 0;
    size_t maxFaces = 0;
};

}
