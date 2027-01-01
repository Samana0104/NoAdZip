#include "NArchiveWriter.h"

#include "NArchiveError.h"
#include "NDataManager.h"

namespace NoAdZip
{

QList<NPackItem> NPackJob::GetFiles(const QString& slot) const
{
    QList<NPackItem> files;
    for(const NPackItem& item : this->items)
    {
        if(item.slot != slot || item.isDirectory)
        {
            continue;
        }
        if(item.IsLink())
        {
            ThrowUnsupported(item.path);
        }
        files.push_back(item);
    }
    return files;
}

const NPackItem* NPackJob::FindFile(const QString& slot) const
{
    const auto found = std::ranges::find_if(this->items, [&slot](const NPackItem& item)
                                            {
                                                return item.slot == slot && !item.isDirectory;
                                            });
    return found == this->items.end() ? nullptr : &*found;
}

const NPackItem& NPackJob::GetFile(const QString& slot) const
{
    const NPackItem* item = FindFile(slot);
    if(!item)
    {
        throw NArchiveError(NArchiveErrorKind::EMPTY_SLOT, Text(QStringLiteral("slot.") + slot));
    }
    return *item;
}

bool NArchiveWriter::CanPackMany() const
{
    return true;
}

bool NArchiveWriter::CanEncrypt() const
{
    return false;
}

QList<NPackSlot> NArchiveWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    NPackSlot slot;
    slot.key = NPackSlot::MAIN;
    slot.isRequired = true;
    return { slot };
}

bool NArchiveWriter::IsFolderRoot([[maybe_unused]] const QString& suffix) const
{
    return false;
}

}
