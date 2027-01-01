#include "NPackTree.h"

#include <QHash>

namespace NoAdZip
{

NPackTree::NPackTree(const QList<NPackItem>& items)
{
    this->nodes.push_back(std::make_unique<NPackNode>());
    QHash<QString, NPackNode*> folders{ { QString(), this->nodes.front().get() } };
    const auto add = [this, &folders](const NPackItem& item)
    {
        const auto node = this->nodes.insert(this->nodes.end(), std::make_unique<NPackNode>())->get();
        node->item = &item;
        node->name = item.path.section(QLatin1Char('/'), -1);
        node->parent = folders.value(item.path.section(QLatin1Char('/'), 0, -2));
        node->parent->children.push_back(node);
        if(item.isDirectory)
        {
            folders.insert(item.path, node);
        }
    };
    for(const NPackItem& item : items)
    {
        // Files of some slots come without their folders.
        const qsizetype depth = item.path.count(QLatin1Char('/'));
        for(qsizetype level = 1; level <= depth; level++)
        {
            const QString path = item.path.section(QLatin1Char('/'), 0, level - 1);
            if(!folders.contains(path))
            {
                NPackItem folder;
                folder.path = path;
                folder.isDirectory = true;
                folder.modified = item.modified;
                add(**this->madeFolders.insert(this->madeFolders.end(), std::make_unique<NPackItem>(folder)));
            }
        }
        if(!item.isDirectory || !folders.contains(item.path))
        {
            add(item);
        }
    }
    for(size_t index = 0; index < this->nodes.size(); index++)
    {
        this->nodes[index]->index = index;
        std::ranges::sort(this->nodes[index]->children, {}, [](const NPackNode* node)
                          {
                              return node->name.toUtf8();
                          });
    }
}

const NPackNode& NPackTree::GetRoot() const
{
    return *this->nodes.front();
}

const std::vector<std::unique_ptr<NPackNode>>& NPackTree::GetNodes() const
{
    return this->nodes;
}

}
