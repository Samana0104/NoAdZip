#pragma once

#include <QFileInfo>
#include <QSet>
#include <QStringList>

#include "NPackItem.h"

namespace NoAdZip
{

// Finds everything that goes into a new archive: the given files, and the given folders with all that is in them.
class NPackCollector final
{
public:
    // isRoot: a single folder stands for what is in it. excludedFile: usually the new archive itself. Throws READ_FAILED if a path does not exist.
    [[nodiscard]] static QList<NPackItem> Collect(const QStringList& paths, bool isRoot, const QString& excludedFile, const std::atomic_bool& isCanceled);

private:
    NPackCollector(const QString& excludedFile, const std::atomic_bool& isCanceled);

    void Add(const QFileInfo& info, const QString& path);
    void AddFolder(const QString& source, const QString& path);
    // Two files from different folders can have the same name.
    [[nodiscard]] QString MakeUnique(const QString& name);

    QString excludedFile;
    const std::atomic_bool& isCanceled;
    QList<NPackItem> items;
    QSet<QString> usedNames;
};

}
