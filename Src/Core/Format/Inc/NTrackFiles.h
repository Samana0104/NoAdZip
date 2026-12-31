#pragma once

#include <QMap>

#include "NFileReader.h"

namespace NoAdZip
{

// Joins the files that a list of tracks names. Each file is added once.
class NTrackFiles final
{
public:
    explicit NTrackFiles(NFileReaderPtr file);

    // The file itself, if the list came from a file next to it
    void AddSelf();
    // Returns the place in the joined file. name: only its last part counts
    [[nodiscard]] NExtent Add(const QString& name);

    // The path of a file next to another one, with the same name and another suffix. Empty if there is none.
    [[nodiscard]] static QString FindTwin(const NFileReader& file, const QStringList& suffixes);

private:
    NFileReaderPtr file;
    QMap<QString, size_t> parts;
};

}
