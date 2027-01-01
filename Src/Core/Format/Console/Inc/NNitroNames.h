#pragma once

#include "NPackTree.h"

namespace NoAdZip
{

// The table of folders and files in cartridges and packs of the DS
class NNitroNames final
{
public:
    // firstNumber: of the first file
    NNitroNames(const NPackNode& root, quint16 firstNumber);

    [[nodiscard]] const std::vector<quint8>& GetTable() const;
    // In the order of their numbers
    [[nodiscard]] const std::vector<const NPackItem*>& GetFiles() const;

private:
    std::vector<quint8> table;
    std::vector<const NPackItem*> files;
};

}
