#pragma once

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
    QString linkTarget; // not empty for symbolic links

    // The data of a link is its target.
    [[nodiscard]] bool IsLink() const
    {
        return !this->linkTarget.isEmpty();
    }
};

}
