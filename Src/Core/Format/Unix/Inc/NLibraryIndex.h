#pragma once

#include <QByteArray>

namespace NoAdZip
{

// The tables at the start of a library, which tell the linker what file has what name
class NLibraryIndex final
{
public:
    // fileSizes: with the header of each file, up to the next one
    NLibraryIndex(std::vector<std::vector<QByteArray>> names, std::vector<quint64> fileSizes);

    [[nodiscard]] bool IsEmpty() const;
    // The table that all systems know. The positions are large, so their start has to be known: firstFile.
    [[nodiscard]] QByteArray MakeTable(quint64 firstFile) const;
    // The second table of Windows, which is sorted
    [[nodiscard]] QByteArray MakeWindowsTable(quint64 firstFile) const;
    // Names that more than one file has stay only with the first one. This is how libraries of Windows are.
    void RemoveDoubles();

private:
    std::vector<quint32> GetPositions(quint64 firstFile) const;

    std::vector<std::vector<QByteArray>> names; // of each file
    std::vector<quint64> fileSizes;
};

}
