#pragma once

#include <QDateTime>
#include <QString>

namespace NoAdZip
{

// One entry in an archive
struct NArchiveEntry
{
    QString path;    // path inside the archive, separated by '/'
    qint64 size = 0; // size after extraction
    QDateTime modified;
    bool isDirectory = false;
};

}
