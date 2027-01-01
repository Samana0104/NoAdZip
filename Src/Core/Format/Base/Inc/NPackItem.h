#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QString>

namespace NoAdZip
{

// One file, folder, or link that goes into a new archive
struct NPackItem
{
    QString source; // path on disk
    QString path;   // path inside the archive, separated by '/', without one at the end
    quint64 size = 0;
    QDateTime modified;
    bool isDirectory = false;
    bool isExecutable = false;
    QString linkTarget;             // not empty for symbolic links
    std::optional<QByteArray> made; // the data, if it is not from the disk
    QString slot;                   // the key of the NPackSlot that holds this

    // A file that a writer adds by itself. Its slot is empty.
    [[nodiscard]] static NPackItem Make(const QString& path, const QByteArray& data)
    {
        NPackItem item;
        item.path = path;
        item.size = static_cast<quint64>(data.size());
        item.made = data;
        return item;
    }

    // The data of a link is its target.
    [[nodiscard]] bool IsLink() const
    {
        return !this->linkTarget.isEmpty();
    }
};

}
