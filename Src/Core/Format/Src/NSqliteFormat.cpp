#include "NSqliteFormat.h"

#include <QLocale>

#include "NMemorySource.h"
#include "NPackedReader.h"
#include "NSqliteTable.h"

namespace NoAdZip
{

namespace
{

constexpr qsizetype MAX_SCHEMA_SIZE = 64 * 1024 * 1024;

// Writes the rows of a table as CSV. NULL is an empty cell, and an empty text is "".
class NSqliteCsvSource final : public NByteSource
{
public:
    NSqliteCsvSource(const NSqliteFilePtr& file, quint32 rootPage, const QString& statement)
        : table(NSqliteTable::Parse(statement))
        , cursor(file, rootPage, this->table.hasRowId)
    {
        this->buffer = QByteArrayLiteral("\xEF\xBB\xBF"); // Without this mark, Excel reads the file in the code page of the system.
        bool isFirst = true;
        for(const NSqliteColumn& column : this->table.columns)
        {
            if(!column.isVirtual)
            {
                AddSeparator(isFirst);
                AddText(column.name.toUtf8());
            }
        }
        this->buffer += "\r\n";
    }

    [[nodiscard]] size_t Read(quint8* out, size_t size) override
    {
        while(this->position == this->buffer.size())
        {
            this->buffer.truncate(0); // keeps the memory
            this->position = 0;
            if(!this->cursor.Next(this->row))
            {
                return 0;
            }
            AddRow();
        }
        const size_t count = std::min(size, static_cast<size_t>(this->buffer.size() - this->position));
        std::memcpy(out, this->buffer.constData() + this->position, count);
        this->position += static_cast<qsizetype>(count);
        return count;
    }

private:
    void AddRow()
    {
        const std::vector<NSqliteColumn>& columns = this->table.columns;
        this->cells.assign(columns.size(), nullptr);
        for(size_t index = 0; index < this->table.storedColumns.size(); index++)
        {
            const size_t column = this->table.storedColumns[index];
            if(index < this->row.values.size())
            {
                this->cells[column] = &this->row.values[index];
            }
            else if(columns[column].defaultValue)
            {
                this->cells[column] = &*columns[column].defaultValue;
            }
            else
            {
                ThrowUnsupported(QStringLiteral("SQLite DEFAULT"));
            }
        }

        bool isFirst = true;
        for(size_t index = 0; index < columns.size(); index++)
        {
            if(columns[index].isVirtual)
            {
                continue;
            }
            AddSeparator(isFirst);
            const NSqliteValue& value = *this->cells[index];
            if(columns[index].isRowId && value.kind == NSqliteKind::NONE)
            {
                this->buffer += QByteArray::number(this->row.id);
            }
            else
            {
                AddValue(value, columns[index].isReal);
            }
        }
        this->buffer += "\r\n";
    }

    void AddValue(const NSqliteValue& value, bool isReal)
    {
        switch(value.kind)
        {
        case NSqliteKind::NONE:
            break;
        case NSqliteKind::INTEGER:
            if(isReal)
            {
                AddReal(static_cast<double>(value.integer));
            }
            else
            {
                this->buffer += QByteArray::number(value.integer);
            }
            break;
        case NSqliteKind::REAL:
            AddReal(value.real);
            break;
        case NSqliteKind::TEXT:
            AddText(value.bytes);
            break;
        case NSqliteKind::BLOB:
            this->buffer += "X'";
            this->buffer += value.bytes.toHex().toUpper();
            this->buffer += '\'';
            break;
        }
    }

    void AddReal(double real)
    {
        const QByteArray text = QByteArray::number(real, 'g', QLocale::FloatingPointShortest);
        this->buffer += text;
        const bool isWhole = std::isfinite(real) && !text.contains('.') && !text.contains('e');
        if(isWhole)
        {
            this->buffer += ".0";
        }
    }

    void AddText(const QByteArray& text)
    {
        const bool isPlain = !text.isEmpty() && !text.contains('"') && !text.contains(',') && !text.contains('\n') && !text.contains('\r');
        if(isPlain)
        {
            this->buffer += text;
            return;
        }
        this->buffer += '"';
        this->buffer += QByteArray(text).replace("\"", "\"\"");
        this->buffer += '"';
    }

    void AddSeparator(bool& isFirst)
    {
        if(!isFirst)
        {
            this->buffer += ',';
        }
        isFirst = false;
    }

    NSqliteTable table;
    NSqliteCursor cursor;
    NSqliteRow row;
    std::vector<const NSqliteValue*> cells; // of the current row, by column
    QByteArray buffer;                      // of one row
    qsizetype position = 0;
};

}

QStringList NSqliteFormat::GetSuffixes() const
{
    return { QStringLiteral("db"), QStringLiteral("db3"), QStringLiteral("sqlite"), QStringLiteral("sqlite3") };
}

bool NSqliteFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = NSqliteFile::IsMatch(file);
    return isMatch;
}

NArchiveReaderPtr NSqliteFormat::Open(const NFileReaderPtr& file) const
{
    constexpr size_t SCHEMA_COLUMNS = 5; // type, name, table, root page, statement
    const NSqliteFilePtr database = std::make_shared<NSqliteFile>(file);
    auto reader = std::make_unique<NPackedReader>();
    QByteArray schema;
    NSqliteCursor cursor(database, 1, true);
    NSqliteRow row;
    while(cursor.Next(row))
    {
        if(row.values.size() < SCHEMA_COLUMNS)
        {
            ThrowDamaged();
        }
        const QByteArray& statement = row.values[4].bytes;
        if(!statement.isEmpty())
        {
            schema += statement + ";\n";
        }
        if(schema.size() > MAX_SCHEMA_SIZE)
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
        // Views and virtual tables have no root page.
        const qint64 rootPage = row.values[3].integer;
        if(row.values[0].bytes != "table" || rootPage == 0)
        {
            continue;
        }
        if(rootPage < 0 || rootPage > std::numeric_limits<quint32>::max())
        {
            ThrowDamaged();
        }
        NArchiveEntry entry;
        entry.path = QString::fromUtf8(row.values[1].bytes).replace(QLatin1Char('/'), QLatin1Char('_')).replace(QLatin1Char('\\'), QLatin1Char('_')) + QStringLiteral(".csv");
        entry.size = NArchiveEntry::UNKNOWN_SIZE;
        reader->AddFile(std::move(entry), std::nullopt, std::nullopt, [database, rootPage, statement = QString::fromUtf8(statement)]
                        {
                            NSourcePtr source = std::make_unique<NSqliteCsvSource>(database, static_cast<quint32>(rootPage), statement);
                            return source;
                        });
    }

    NArchiveEntry entry;
    entry.path = QStringLiteral("schema.sql");
    entry.size = schema.size();
    reader->AddFile(std::move(entry), static_cast<quint64>(schema.size()), std::nullopt, [schema]
                    {
                        NSourcePtr source = std::make_unique<NMemorySource>(schema);
                        return source;
                    });
    return reader;
}

}
