#pragma once

#include <QHash>

#include "NFileReader.h"

namespace NoAdZip
{

// The pages of an SQLite database. Safe to use from several threads.
class NSqliteFile final
{
public:
    explicit NSqliteFile(NFileReaderPtr newFile);

    [[nodiscard]] static bool IsMatch(const NFileReader& file);

    // The first page has the number 1.
    [[nodiscard]] QByteArray ReadPage(quint32 number) const;
    [[nodiscard]] quint32 GetPageCount() const;
    // Size of a page without the space at its end that extensions use
    [[nodiscard]] quint32 GetUsableSize() const;
    // Converts a text of the database to UTF-8.
    [[nodiscard]] QByteArray ToUtf8(const QByteArray& text) const;

private:
    // Changes that are not in the database yet are in a second file, "name-wal".
    void ReadLog();

    NFileReaderPtr file;
    quint64 mainSize = 0;
    quint32 pageSize = 0;
    quint32 usableSize = 0;
    quint32 encoding = 0;
    QHash<quint32, quint64> newPages; // page → position in the joined file
};

using NSqliteFilePtr = std::shared_ptr<const NSqliteFile>;

}
