#include "NSqliteWriter.h"

#include "NArchiveError.h"
#include "NCsvReader.h"
#include "NNameDecoder.h"
#include "NSqliteBuilder.h"

namespace NoAdZip
{

namespace
{

constexpr QLatin1StringView SLOT_TABLES{ "tables" };

enum class NCellKind
{
    NONE,
    INTEGER,
    REAL,
    TEXT,
    BLOB
};

struct NCell
{
    NCellKind kind = NCellKind::NONE;
    qint64 integer = 0;
    double real = 0;
    QByteArray bytes;
};

// A number only counts as one if it is written in the usual way. "007" and "+5" stay texts.
NCell ReadCell(const QString& text)
{
    NCell cell;
    cell.bytes = text.toUtf8();
    bool isInteger = false;
    bool isReal = false;
    cell.integer = cell.bytes.toLongLong(&isInteger);
    cell.real = cell.bytes.toDouble(&isReal);
    const QByteArray shortest = QByteArray::number(cell.real, 'g', QLocale::FloatingPointShortest);
    if(text.isEmpty())
    {
        cell.kind = NCellKind::NONE;
    }
    else if(isInteger && QByteArray::number(cell.integer) == cell.bytes)
    {
        cell.kind = NCellKind::INTEGER;
        cell.real = static_cast<double>(cell.integer);
    }
    else if(isReal && std::isfinite(cell.real) && (shortest == cell.bytes || shortest + ".0" == cell.bytes))
    {
        cell.kind = NCellKind::REAL;
    }
    else if(cell.bytes.startsWith("X'") && cell.bytes.endsWith('\'') && cell.bytes.size() > 2 && "X'" + QByteArray::fromHex(cell.bytes.sliced(2).chopped(1)).toHex().toUpper() + '\'' == cell.bytes)
    {
        cell.kind = NCellKind::BLOB;
        cell.bytes = QByteArray::fromHex(cell.bytes.sliced(2).chopped(1));
    }
    else
    {
        cell.kind = NCellKind::TEXT;
    }
    return cell;
}

// The type of a column that all of its cells have. Without one, SQLite leaves every cell as it is.
QByteArray FindType(const QList<QStringList>& rows, qsizetype column)
{
    std::array<bool, 5> has{};
    for(const QStringList& row : rows | std::views::drop(1))
    {
        has[static_cast<size_t>(ReadCell(row.value(column)).kind)] = true;
    }
    const auto hasKind = [&has](NCellKind kind)
    {
        return has[static_cast<size_t>(kind)];
    };
    const bool hasNumber = hasKind(NCellKind::INTEGER) || hasKind(NCellKind::REAL);
    const bool hasOther = hasKind(NCellKind::TEXT) || hasKind(NCellKind::BLOB);
    QByteArray type;
    if(hasNumber && !hasOther)
    {
        type = hasKind(NCellKind::REAL) ? QByteArrayLiteral("REAL") : QByteArrayLiteral("INTEGER");
    }
    else if(hasKind(NCellKind::TEXT) && !hasNumber && !hasKind(NCellKind::BLOB))
    {
        type = QByteArrayLiteral("TEXT");
    }
    else if(hasKind(NCellKind::BLOB) && !hasNumber && !hasKind(NCellKind::TEXT))
    {
        type = QByteArrayLiteral("BLOB");
    }
    return type;
}

QByteArray QuoteName(const QString& name)
{
    return '"' + name.toUtf8().replace('"', "\"\"") + '"';
}

// Names have to be different, whatever the case of the letters.
QString MakeUnique(const QString& name, QStringList& used)
{
    QString result = name;
    for(int number = 2; used.contains(result, Qt::CaseInsensitive); number++)
    {
        result = name + QLatin1Char('_') + QString::number(number);
    }
    used.push_back(result);
    return result;
}

void AddCell(NSqliteBuilder::NRecord& record, const NCell& cell, bool isReal)
{
    switch(cell.kind)
    {
    case NCellKind::NONE:
        record.AddNull();
        break;
    case NCellKind::INTEGER:
        if(isReal)
        {
            record.AddReal(cell.real);
        }
        else
        {
            record.AddInteger(cell.integer);
        }
        break;
    case NCellKind::REAL:
        record.AddReal(cell.real);
        break;
    case NCellKind::TEXT:
        record.AddText(cell.bytes);
        break;
    case NCellKind::BLOB:
        record.AddBlob(cell.bytes);
        break;
    }
}

void AddTable(NSqliteBuilder& database, const QString& name, const QList<QStringList>& rows)
{
    constexpr qsizetype MAX_COLUMNS = 2000; // the usual limit of SQLite
    qsizetype columnCount = 1;
    for(const QStringList& row : rows)
    {
        columnCount = std::max(columnCount, row.size());
    }
    if(columnCount > MAX_COLUMNS)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    QStringList usedNames;
    QByteArrayList columns;
    std::vector<bool> areReal;
    for(qsizetype column = 0; column < columnCount; column++)
    {
        const QString title = rows.isEmpty() ? QString() : rows.first().value(column);
        const QByteArray type = FindType(rows, column);
        const QByteArray columnName = QuoteName(MakeUnique(title.isEmpty() ? QStringLiteral("column%1").arg(column + 1) : title, usedNames));
        columns.push_back(type.isEmpty() ? columnName : columnName + ' ' + type);
        areReal.push_back(type == "REAL");
    }
    for(const QStringList& row : rows | std::views::drop(1))
    {
        NSqliteBuilder::NRecord record;
        for(qsizetype column = 0; column < columnCount; column++)
        {
            AddCell(record, ReadCell(row.value(column)), areReal[static_cast<size_t>(column)]);
        }
        database.AddRow(record);
    }
    database.FinishTable(name.toUtf8(), "CREATE TABLE " + QuoteName(name) + " (" + columns.join(", ") + ')');
}

}

QStringList NSqliteWriter::GetSuffixes() const
{
    return { QStringLiteral("db"), QStringLiteral("db3"), QStringLiteral("sqlite"), QStringLiteral("sqlite3") };
}

QList<NPackSlot> NSqliteWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    return { { .key = SLOT_TABLES, .patterns = { QStringLiteral("*.csv") }, .isRequired = true, .choices = {}, .value = {} } };
}

void NSqliteWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    NSqliteBuilder database(out);
    QStringList usedNames;
    const QList<NPackItem> files = job.GetFiles(SLOT_TABLES);
    for(const NPackItem& file : files)
    {
        const QString name = file.path.section(QLatin1Char('/'), -1).section(QLatin1Char('.'), 0, -2);
        // Names like these belong to SQLite itself.
        const bool isReserved = name.startsWith(QLatin1StringView("sqlite_"), Qt::CaseInsensitive);
        const QList<QStringList> rows = NCsvReader::Parse(NNameDecoder::Decode(input.Read(file)).remove(QChar::ByteOrderMark));
        AddTable(database, MakeUnique(isReserved ? QLatin1Char('_') + name : name, usedNames), rows);
    }
    database.Finish();
}

}
