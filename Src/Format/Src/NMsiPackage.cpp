#include "NMsiPackage.h"

#include <QFileInfo>
#include <QtEndian>

#include "NByteParser.h"
#include "NCabParser.h"
#include "NNameDecoder.h"
#include "NNestedReader.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 MAX_STREAM_SIZE = 256ULL * 1024 * 1024;

quint32 ReadNumber(const char* data, size_t size)
{
    quint32 value = 0;
    for(size_t index = 0; index < size; index++)
    {
        value |= static_cast<quint32>(static_cast<quint8>(data[index])) << (8 * index);
    }
    return value;
}

}

NMsiPackage::NMsiPackage(NFileReaderPtr file, QHash<QString, std::vector<NExtent>> streams)
    : file(std::move(file))
    , streams(std::move(streams))
{
}

QByteArray NMsiPackage::ReadStream(const QString& name) const
{
    QByteArray data;
    const auto found = this->streams.constFind(name);
    if(found != this->streams.constEnd())
    {
        const NFileReader reader(this->file, *found);
        if(reader.GetSize() > MAX_STREAM_SIZE)
        {
            ThrowDamaged();
        }
        data = reader.ReadBlock(0, reader.GetSize());
    }
    return data;
}

void NMsiPackage::ReadStrings()
{
    constexpr quint32 LONG_NUMBERS = 0x80000000;
    constexpr quint32 CODE_PAGE_MASK = 0xFFFF;
    constexpr size_t LONG_STRING_SIZE = 3;
    const QByteArray data = ReadStream(QStringLiteral("!_StringData"));
    NByteParser pool(ReadStream(QStringLiteral("!_StringPool")));
    const quint32 header = pool.ReadLe32();
    if((header & LONG_NUMBERS) != 0)
    {
        this->stringSize = LONG_STRING_SIZE;
    }
    qsizetype position = 0;
    this->strings.emplace_back(); // number 0 is no string
    while(pool.GetLeft() >= sizeof(quint32))
    {
        quint32 size = pool.ReadLe16();
        const quint16 useCount = pool.ReadLe16();
        if(size == 0 && useCount != 0)
        {
            size = pool.ReadLe32(); // a string of 64 KB or more
        }
        if(size > static_cast<quint64>(data.size() - position))
        {
            ThrowDamaged();
        }
        this->strings.push_back(NNameDecoder::Decode(data.sliced(position, size), header & CODE_PAGE_MASK));
        position += size;
    }
}

void NMsiPackage::ReadColumns()
{
    constexpr quint32 TYPE_BINARY = 0x0900;
    constexpr quint32 TYPE_BINARY_MASK = 0x0F00;
    constexpr quint32 TYPE_STRING = 0x0800;
    constexpr quint32 SIZE_MASK = 0xFF;
    // The table of columns describes all tables except itself.
    std::vector<NColumn> columns{ { QStringLiteral("Table"), TYPE_STRING, 0, 0 },
                                  { QStringLiteral("Number"), sizeof(quint16), 0, 0 },
                                  { QStringLiteral("Name"), TYPE_STRING, 0, 0 },
                                  { QStringLiteral("Type"), sizeof(quint16), 0, 0 } };
    const auto addSizes = [this](std::vector<NColumn>& list)
    {
        size_t offset = 0;
        for(NColumn& column : list)
        {
            column.offset = offset;
            if((column.type & TYPE_BINARY_MASK) == TYPE_BINARY)
            {
                column.size = sizeof(quint16);
            }
            else if((column.type & TYPE_STRING) != 0)
            {
                column.size = this->stringSize;
            }
            else
            {
                column.size = (column.type & SIZE_MASK) <= sizeof(quint16) ? sizeof(quint16) : sizeof(quint32);
            }
            offset += column.size;
        }
    };
    const QString tableName = QStringLiteral("_Columns");
    addSizes(columns);
    this->tables.insert(tableName, columns);
    for(const NRow& row : ReadTable(tableName)) // the rows are sorted by table and number
    {
        this->tables[row.value(QStringLiteral("Table"))].push_back({ row.value(QStringLiteral("Name")), row.value(QStringLiteral("Type")).toUInt() & 0xFFFF, 0, 0 });
    }
    for(std::vector<NColumn>& table : this->tables)
    {
        addSizes(table);
    }
}

std::vector<NMsiPackage::NRow> NMsiPackage::ReadTable(const QString& name) const
{
    constexpr quint32 TYPE_STRING = 0x0800;
    const std::vector<NColumn> columns = this->tables.value(name);
    const QByteArray data = ReadStream(QLatin1Char('!') + name);
    std::vector<NRow> rows;
    if(columns.empty() || data.isEmpty())
    {
        return rows;
    }
    // All values of the first column come first, then those of the second one, and so on.
    const size_t rowSize = columns.back().offset + columns.back().size;
    const size_t rowCount = static_cast<size_t>(data.size()) / rowSize;
    rows.resize(rowCount);
    for(const NColumn& column : columns)
    {
        const char* values = data.constData() + column.offset * rowCount;
        for(size_t index = 0; index < rowCount; index++)
        {
            const quint32 number = ReadNumber(values + index * column.size, column.size);
            QString value;
            if((column.type & TYPE_STRING) != 0)
            {
                if(number >= this->strings.size())
                {
                    ThrowDamaged();
                }
                value = this->strings[number];
            }
            else if(number != 0)
            {
                const qint64 bias = 1LL << (column.size * 8 - 1); // so that 0 can mean "no value"
                value = QString::number(static_cast<qint64>(number) - bias);
            }
            rows[index].insert(column.name, value);
        }
    }
    return rows;
}

QString NMsiPackage::GetLongName(const QString& name)
{
    const QString longName = name.section(QLatin1Char('|'), -1);
    return longName;
}

QString NMsiPackage::GetFolderPath(const QString& folder) const
{
    constexpr int MAX_DEPTH = 64;
    QString path;
    QString current = folder;
    int depth = 0;
    while(!current.isEmpty() && depth < MAX_DEPTH)
    {
        const NFolder item = this->folders.value(current);
        const bool isRoot = item.parent.isEmpty() || item.parent == current;
        if(!isRoot && item.name != QLatin1StringView("."))
        {
            path.prepend(item.name + QLatin1Char('/'));
        }
        else if(!isRoot && current.endsWith(QLatin1StringView("Folder")))
        {
            // A folder of Windows, such as ProgramFilesFolder. Only its number is in the table.
            path.prepend(current.chopped(6) + QLatin1Char('/'));
        }
        current = isRoot ? QString() : item.parent;
        depth++;
    }
    return path;
}

NArchiveReaderPtr NMsiPackage::Open()
{
    ReadStrings();
    ReadColumns();
    for(const NRow& row : ReadTable(QStringLiteral("Directory")))
    {
        const QString name = row.value(QStringLiteral("DefaultDir")).section(QLatin1Char(':'), 0, 0); // the target, then the source
        this->folders.insert(row.value(QStringLiteral("Directory")), { row.value(QStringLiteral("Directory_Parent")), GetLongName(name) });
    }
    QHash<QString, QString> componentFolders;
    for(const NRow& row : ReadTable(QStringLiteral("Component")))
    {
        componentFolders.insert(row.value(QStringLiteral("Component")), row.value(QStringLiteral("Directory_")));
    }
    QHash<QString, QString> paths;
    for(const NRow& row : ReadTable(QStringLiteral("File")))
    {
        const QString folder = componentFolders.value(row.value(QStringLiteral("Component_")));
        paths.insert(row.value(QStringLiteral("File")), GetFolderPath(folder) + GetLongName(row.value(QStringLiteral("FileName"))));
    }

    auto reader = std::make_unique<NNestedReader>();
    for(const NRow& row : ReadTable(QStringLiteral("Media")))
    {
        const QString cabinet = row.value(QStringLiteral("Cabinet"));
        NFileReaderPtr source;
        if(cabinet.startsWith(QLatin1Char('#')))
        {
            const auto found = this->streams.constFind(cabinet.sliced(1));
            if(found == this->streams.constEnd())
            {
                ThrowDamaged();
            }
            source = std::make_shared<NFileReader>(this->file, *found);
        }
        else if(!cabinet.isEmpty())
        {
            // A file next to the installer. Only the name counts, so it cannot point to another folder.
            const QString path = QFileInfo(this->file->GetPath()).path() + QLatin1Char('/') + QFileInfo(cabinet).fileName();
            if(!QFile::exists(path))
            {
                continue;
            }
            source = std::make_shared<NFileReader>(path);
        }
        else
        {
            continue;
        }
        reader->Add(NCabParser(source, 0).Parse(), [&paths](const QString& name)
                    {
                        const QString path = paths.value(name, name);
                        return path;
                    });
    }
    NArchiveReaderPtr result;
    if(!reader->GetEntries().isEmpty())
    {
        result = std::move(reader);
    }
    return result;
}

}
