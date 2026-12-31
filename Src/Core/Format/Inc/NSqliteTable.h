#pragma once

#include "NSqliteCursor.h"

namespace NoAdZip
{

struct NSqliteColumn
{
    QString name;
    QString type;
    bool isReal = false;    // whole numbers are stored as integers to save space
    bool isRowId = false;   // the value is the number of the row and not stored with it
    bool isVirtual = false; // computed and not stored at all
    // Rows that are older than the column do not have it. Not set if the default is an expression.
    std::optional<NSqliteValue> defaultValue = NSqliteValue();
};

// The columns of a table. The database only has the statement that made the table.
struct NSqliteTable
{
    std::vector<NSqliteColumn> columns;
    std::vector<size_t> storedColumns; // in the order of the values in a row
    bool hasRowId = true;

    // Reads a CREATE TABLE statement. Throws UNSUPPORTED if it cannot be understood.
    [[nodiscard]] static NSqliteTable Parse(const QString& statement);
};

}
