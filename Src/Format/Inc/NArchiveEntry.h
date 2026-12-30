#pragma once

#include <QDateTime>
#include <QString>

namespace NoAdZip
{

// One entry in an archive
struct NArchiveEntry
{
    QString path;    // path inside the archive, separated by '/'
    qint64 size = 0; // size after extraction, UNKNOWN_SIZE if the archive does not say
    QDateTime modified;
    bool isDirectory = false;
    bool isExecutable = false; // from the Unix permissions
    bool isHardLink = false;   // linkTarget is another entry with the same data
    bool isEncrypted = false;  // the data needs a password
    bool isLinkData = false;   // a symbolic link whose target is the data of the entry
    QString linkTarget;        // not empty for other links

    static constexpr qint64 UNKNOWN_SIZE = -1;
};

}
