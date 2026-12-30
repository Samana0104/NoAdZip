#pragma once

#include <QByteArray>
#include <QHash>
#include <QString>

#include "NArchiveReader.h"
#include "NFileReader.h"

namespace NoAdZip
{

// The files in a Windows installer. They are in cabinets under short names, and the tables of the installer tell
// where they go.
class NMsiPackage final
{
public:
    // streams: the parts of the compound file, by name
    NMsiPackage(NFileReaderPtr file, QHash<QString, std::vector<NExtent>> streams);

    // Returns nullptr if there are no cabinets with files.
    [[nodiscard]] NArchiveReaderPtr Open();

private:
    struct NColumn
    {
        QString name;
        quint32 type = 0;
        size_t offset = 0; // of the column for a table with one row
        size_t size = 0;
    };
    struct NFolder
    {
        QString parent;
        QString name;
    };
    using NRow = QHash<QString, QString>; // values by the name of the column

    [[nodiscard]] QByteArray ReadStream(const QString& name) const;
    void ReadStrings();
    void ReadColumns();
    [[nodiscard]] std::vector<NRow> ReadTable(const QString& name) const;
    [[nodiscard]] QString GetFolderPath(const QString& folder) const;
    // The long part of names such as "SHORT~1.TXT|long name.txt"
    [[nodiscard]] static QString GetLongName(const QString& name);

    NFileReaderPtr file;
    QHash<QString, std::vector<NExtent>> streams;
    std::vector<QString> strings;
    size_t stringSize = sizeof(quint16); // of the number of a string in a table
    QHash<QString, std::vector<NColumn>> tables;
    QHash<QString, NFolder> folders;
};

}
