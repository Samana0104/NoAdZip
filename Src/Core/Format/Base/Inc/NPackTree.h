#pragma once

#include "NPackItem.h"

namespace NoAdZip
{

struct NPackNode
{
    const NPackItem* item = nullptr; // nullptr for the top folder
    NPackNode* parent = nullptr;     // nullptr for the top folder
    QString name;
    std::vector<NPackNode*> children; // sorted by the bytes of their names in UTF-8
    size_t index = 0;                 // in the list of all nodes

    [[nodiscard]] bool IsDirectory() const
    {
        return !this->item || this->item->isDirectory;
    }
};

// The files that go into a new archive as a tree, for formats that store their folders like a disk does. The items have to live as long as this.
class NPackTree final
{
public:
    explicit NPackTree(const QList<NPackItem>& items);

    [[nodiscard]] const NPackNode& GetRoot() const;
    // The top folder first, and folders before what is in them
    [[nodiscard]] const std::vector<std::unique_ptr<NPackNode>>& GetNodes() const;

private:
    std::vector<std::unique_ptr<NPackNode>> nodes;
    std::vector<std::unique_ptr<NPackItem>> madeFolders; // that no item stands for
};

}
