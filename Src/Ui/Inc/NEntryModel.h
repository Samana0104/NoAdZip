#pragma once

#include <QAbstractTableModel>
#include <QIcon>

#include "NArchiveEntry.h"

namespace NoAdZip
{

// List of entries in an archive
class NEntryModel final : public QAbstractTableModel
{
    Q_OBJECT
public:
    enum class NColumn
    {
        NAME,
        SIZE,
        MODIFIED,
        COUNT
    };

    using QAbstractTableModel::QAbstractTableModel;

    void SetEntries(const QList<NArchiveEntry>& newEntries);

    [[nodiscard]] int rowCount(const QModelIndex& parent = {}) const override;
    [[nodiscard]] int columnCount(const QModelIndex& parent = {}) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role) const override;
    [[nodiscard]] QVariant headerData(int section, Qt::Orientation orientation, int role) const override;

private:
    QList<NArchiveEntry> entries;
    QIcon folderIcon{ QStringLiteral(":/Res/Icons/folder.svg") };
    QIcon fileIcon{ QStringLiteral(":/Res/Icons/file.svg") };
};

}
