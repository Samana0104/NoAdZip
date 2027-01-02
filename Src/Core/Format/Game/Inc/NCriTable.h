#pragma once

#include <QByteArray>
#include <QHash>

#include "NFileReader.h"

namespace NoAdZip
{

// The tables in files with tools from CRI ("@UTF"): rows and columns with names, where a column can have the same value in all rows
class NCriTable final
{
public:
    static constexpr QLatin1StringView MARK{ "@UTF" };

    // Throws DAMAGED. data: the whole table, which can be encrypted
    explicit NCriTable(QByteArray data);

    [[nodiscard]] quint32 GetRowCount() const;
    // Empty if there is no such column, or if it has no value
    [[nodiscard]] std::optional<quint64> FindNumber(quint32 row, const QByteArray& name) const;
    [[nodiscard]] QByteArray GetText(quint32 row, const QByteArray& name) const;
    [[nodiscard]] QList<QByteArray> GetNames() const; // of the columns, sorted
    // The place of the bytes in this table
    [[nodiscard]] NExtent GetBytes(quint32 row, const QByteArray& name) const;

private:
    enum class NKind : quint8
    {
        U8 = 0,
        S8 = 1,
        U16 = 2,
        S16 = 3,
        U32 = 4,
        S32 = 5,
        U64 = 6,
        S64 = 7,
        FLOAT = 8,
        TEXT = 10,
        BYTES = 11
    };
    struct NColumn
    {
        NKind kind = NKind::U8;
        bool isSame = false; // the value is in the list of columns
        quint64 offset = 0;  // in the table, or in the row
    };

    [[nodiscard]] static size_t GetSize(NKind kind);
    [[nodiscard]] static QByteArray Decrypt(QByteArray data);
    // Throws DAMAGED if it lies outside of the table.
    [[nodiscard]] const quint8* Get(quint64 offset, quint64 size) const;
    [[nodiscard]] QByteArray ReadText(quint64 offset) const;
    // Where the value is, or nothing
    [[nodiscard]] std::optional<std::pair<NKind, quint64>> Find(quint32 row, const QByteArray& name) const;

    QByteArray data;
    quint64 rowsOffset = 0;
    quint64 textsOffset = 0;
    quint64 bytesOffset = 0;
    quint32 rowSize = 0;
    quint32 rowCount = 0;
    QHash<QByteArray, NColumn> columns;
};

}
