#include "NEntryModel.h"

#include <QLocale>

#include "NDataManager.h"

namespace NoAdZip
{

void NEntryModel::SetEntries(const QList<NArchiveEntry>& newEntries)
{
    beginResetModel();
    this->entries = newEntries;
    endResetModel();
}

int NEntryModel::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : static_cast<int>(this->entries.size());
}

int NEntryModel::columnCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : static_cast<int>(NColumn::COUNT);
}

QVariant NEntryModel::data(const QModelIndex& index, int role) const
{
    if(!checkIndex(index, CheckIndexOption::IndexIsValid))
    {
        return {};
    }
    const NColumn column = static_cast<NColumn>(index.column());
    QVariant value;
    if(role == Qt::TextAlignmentRole && column == NColumn::SIZE)
    {
        value = QVariant::fromValue(Qt::AlignRight | Qt::AlignVCenter);
    }
    else if(role == Qt::DecorationRole && column == NColumn::NAME)
    {
        value = this->entries.at(index.row()).isDirectory ? this->folderIcon : this->fileIcon;
    }
    else if(role == Qt::DisplayRole)
    {
        const NArchiveEntry& entry = this->entries.at(index.row());
        switch(column)
        {
        case NColumn::NAME:
            value = entry.path;
            break;
        case NColumn::SIZE:
            value = entry.isDirectory || entry.size == NArchiveEntry::UNKNOWN_SIZE ? QString() : QLocale().formattedDataSize(entry.size);
            break;
        case NColumn::MODIFIED:
            value = QLocale().toString(entry.modified, QLocale::ShortFormat);
            break;
        case NColumn::COUNT:
            break;
        }
    }
    return value;
}

QVariant NEntryModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    QVariant value;
    if(orientation == Qt::Horizontal && role == Qt::TextAlignmentRole)
    {
        const bool isSize = static_cast<NColumn>(section) == NColumn::SIZE;
        value = QVariant::fromValue((isSize ? Qt::AlignRight : Qt::AlignLeft) | Qt::AlignVCenter);
    }
    else if(orientation == Qt::Horizontal && role == Qt::DisplayRole)
    {
        switch(static_cast<NColumn>(section))
        {
        case NColumn::NAME:
            value = Text("column.name");
            break;
        case NColumn::SIZE:
            value = Text("column.size");
            break;
        case NColumn::MODIFIED:
            value = Text("column.modified");
            break;
        case NColumn::COUNT:
            break;
        }
    }
    return value;
}

}
