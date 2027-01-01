#pragma once

#include "NSqliteFile.h"

namespace NoAdZip
{

enum class NSqliteKind
{
    NONE, // NULL
    INTEGER,
    REAL,
    TEXT,
    BLOB
};

struct NSqliteValue
{
    NSqliteKind kind = NSqliteKind::NONE;
    qint64 integer = 0;
    double real = 0;
    QByteArray bytes; // UTF-8 for TEXT
};

struct NSqliteRow
{
    qint64 id = 0; // 0 in tables without row numbers
    std::vector<NSqliteValue> values;
};

// Goes through all rows of one table, in the order of the keys.
class NSqliteCursor final
{
public:
    // Tables WITHOUT ROWID are stored like an index.
    NSqliteCursor(NSqliteFilePtr file, quint32 rootPage, bool hasRowId);

    // Returns false at the end.
    [[nodiscard]] bool Next(NSqliteRow& row);

private:
    struct NNode
    {
        QByteArray page;
        quint32 header = 0; // position in the page
        quint32 cellCount = 0;
        bool isLeaf = false;
        quint32 step = 0; // inner nodes of an index have a row between two children
    };

    void Enter(quint32 number);
    [[nodiscard]] QByteArray ReadPage(quint32 number);
    [[nodiscard]] static quint32 GetCell(const NNode& node, quint32 index);
    // Reads the row at the position in the page.
    void ReadRow(const QByteArray& page, quint32 position, NSqliteRow& row);
    [[nodiscard]] QByteArray ReadPayload(const QByteArray& page, quint64 position, quint64 size);
    void ReadValues(const QByteArray& payload, NSqliteRow& row) const;

    NSqliteFilePtr file;
    bool hasRowId;
    std::vector<NNode> nodes; // from the root down
    quint32 pagesLeft = 0;    // Every page belongs to one place, so more are a loop.
};

}
