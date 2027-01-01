#pragma once

#include <QHash>
#include <QStringList>

#include "NPackLevel.h"

namespace NoAdZip
{

// What the user wants to pack. The extension of archivePath decides the format.
struct NPackRequest
{
    QString archivePath;
    QStringList paths;                     // files and folders that find their places by their names
    QHash<QString, QStringList> slotPaths; // files and folders for a certain place, by the key of the NPackSlot
    QHash<QString, QString> values;        // of texts and choices, by the key. Missing ones keep their defaults.
    NPackLevel level = NPackLevel::NORMAL;
    QString password; // empty for no encryption
};

}
