#pragma once

#include <QHash>

#include "NByteBuilder.h"

namespace NoAdZip
{

// Builds a table that NCriTable can read.
class NCriTableBuilder final
{
public:
    // What a column holds, and where: in each row, once for all rows, or nowhere
    enum class NField : quint8
    {
        NO_U32 = 0x14,
        NO_U64 = 0x16,
        NO_U16 = 0x12,
        NO_TEXT = 0x1A,
        ONE_TEXT = 0x3A,
        U16 = 0x52,
        U32 = 0x54,
        U64 = 0x56,
        TEXT = 0x5A,
        BYTES = 0x5B
    };
    struct NColumn
    {
        const char* name;
        NField field;
    };

    // All ONE_TEXT columns have no text.
    NCriTableBuilder(const QByteArray& name, std::span<const NColumn> columns);

    // The values of each row, in the order of the columns that are in the rows
    void AddNumber(quint64 value);
    void AddText(const QByteArray& text);
    void AddNoBytes();
    [[nodiscard]] std::vector<quint8> Build() const;

private:
    [[nodiscard]] quint32 FindText(const QByteArray& text);
    // Moves on to the next column of the row.
    [[nodiscard]] NField Next();

    std::vector<NField> fields; // only those in the rows
    size_t column = 0;
    quint16 columnCount = 0;
    quint32 rowCount = 0;
    NByteBuilder columnList;
    NByteBuilder rows;
    QByteArray texts;
    QHash<QByteArray, quint32> textPlaces;
};

}
