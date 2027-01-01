#pragma once

#include <QString>

namespace NoAdZip
{

// The capital letter of each letter, as a table that the file systems of Windows keep on the disk. Names that differ only in this are the same.
class NUpperCase final
{
public:
    NUpperCase();

    [[nodiscard]] const std::vector<quint8>& GetTable() const;
    [[nodiscard]] QString Convert(const QString& name) const;

private:
    std::vector<quint8> table; // 16 bits for each letter
};

}
