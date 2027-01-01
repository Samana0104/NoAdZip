#include "NVolumeTree.h"

namespace NoAdZip
{

namespace
{

constexpr size_t MAX_NAMES = 20 * 1000 * 1000;
constexpr int MAX_DEPTH = 256;

}

NVolumeTree::NNode& NVolumeTree::GetNode(quint64 id)
{
    return this->nodes[id];
}

bool NVolumeTree::HasNode(quint64 id) const
{
    const bool hasNode = this->nodes.contains(id);
    return hasNode;
}

void NVolumeTree::AddName(quint64 parentId, quint64 id, const QString& name)
{
    if(++this->nameCount > MAX_NAMES)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    this->names[parentId].push_back({ id, name });
}

void NVolumeTree::AddTo(NPackedReader& reader, quint64 rootId, const QString& prefix)
{
    this->added.insert(rootId, 0);
    AddDirectory(reader, rootId, prefix, 0);
}

void NVolumeTree::AddDirectory(NPackedReader& reader, quint64 id, const QString& path, int depth)
{
    if(depth > MAX_DEPTH)
    {
        ThrowDamaged();
    }
    for(const NName& name : this->names.take(id))
    {
        const auto node = this->nodes.constFind(name.id);
        if(node == this->nodes.cend())
        {
            continue;
        }
        NArchiveEntry entry = node->entry;
        entry.path = path + name.name;
        const qsizetype index = reader.GetEntries().size();
        const auto known = this->added.constFind(name.id);
        if(known != this->added.cend())
        {
            if(entry.isDirectory)
            {
                ThrowDamaged(); // a loop
            }
            if(node->open)
            {
                entry.isHardLink = true;
                entry.linkTarget = reader.GetEntries().at(*known).path;
            }
            reader.AddEntry(std::move(entry));
            continue;
        }
        this->added.insert(name.id, index);
        if(entry.isDirectory)
        {
            const QString childPath = entry.path + QLatin1Char('/');
            reader.AddEntry(std::move(entry));
            AddDirectory(reader, name.id, childPath, depth + 1);
        }
        else if(node->open)
        {
            const quint64 size = static_cast<quint64>(entry.size);
            reader.AddFile(std::move(entry), size, std::nullopt, node->open);
        }
        else
        {
            reader.AddEntry(std::move(entry)); // a link or an empty file
        }
    }
}

}
