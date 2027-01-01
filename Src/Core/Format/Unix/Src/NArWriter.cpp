#include "NArWriter.h"

#include "NArchiveError.h"
#include "NLibraryIndex.h"
#include "NObjectSymbols.h"
#include "NTimeEncoder.h"

namespace NoAdZip
{

namespace
{

constexpr QLatin1StringView MAGIC{ "!<arch>\n" };

}

QStringList NArWriter::GetSuffixes() const
{
    return { QStringLiteral("ar"), QStringLiteral("a"), QStringLiteral("lib") };
}

void NArWriter::WriteStart(NFileWriter& out)
{
    out.Write(QByteArray(MAGIC.data(), MAGIC.size()));
}

QByteArray NArWriter::MakeHeader(const QByteArray& name, qint64 modified, bool isExecutable, quint64 size)
{
    constexpr qsizetype NAME_SIZE = 16;
    constexpr qsizetype TIME_SIZE = 12;
    constexpr qsizetype OWNER_SIZE = 6;
    constexpr qsizetype MODE_SIZE = 8;
    constexpr qsizetype SIZE_SIZE = 10;
    const QByteArray digits = QByteArray::number(size);
    if(digits.size() > SIZE_SIZE)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    const QByteArray owner = QByteArrayLiteral("0").leftJustified(OWNER_SIZE);
    const QByteArray mode = isExecutable ? QByteArrayLiteral("100755") : QByteArrayLiteral("100644");
    return name.leftJustified(NAME_SIZE) + QByteArray::number(std::max<qint64>(modified, 0)).leftJustified(TIME_SIZE) + owner + owner + mode.leftJustified(MODE_SIZE) + digits.leftJustified(SIZE_SIZE) + "`\n";
}

void NArWriter::Align(NFileWriter& out)
{
    constexpr quint8 PADDING = '\n';
    if(out.GetPos() % 2 != 0)
    {
        out.Write(&PADDING, 1);
    }
}

// What each file gives to the linker. Files that are not objects give nothing.
std::vector<std::vector<QByteArray>> NArWriter::ReadNames(const QList<NPackItem>& files, const NPackInput& input)
{
    constexpr quint64 MAX_SIZE = 1024ULL * 1024 * 1024;
    std::vector<std::vector<QByteArray>> names;
    for(const NPackItem& file : files)
    {
        input.GetMonitor().Advance(0);
        QByteArray data;
        if(file.size <= MAX_SIZE)
        {
            const NSourcePtr source = input.Open(file);
            data.resize(static_cast<qsizetype>(file.size));
            source->ReadExact(reinterpret_cast<quint8*>(data.data()), static_cast<size_t>(data.size()));
        }
        names.push_back(NObjectSymbols::Read(data));
    }
    return names;
}

void NArWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    constexpr qsizetype MAX_SHORT_NAME = 15;
    constexpr quint64 HEADER_SIZE = 60;
    const auto getWholeSize = [](quint64 size)
    {
        return HEADER_SIZE + size + size % 2;
    };
    const bool isWindows = job.suffix == QLatin1StringView("lib");
    const QList<NPackItem> files = job.GetFiles();
    QByteArray longNames;
    std::vector<QByteArray> names;
    std::vector<quint64> sizes;
    for(const NPackItem& file : files)
    {
        QByteArray name = file.path.section(QLatin1Char('/'), -1).toUtf8();
        if(name.size() > MAX_SHORT_NAME || name.contains(' '))
        {
            const QByteArray place = '/' + QByteArray::number(longNames.size());
            longNames += isWindows ? name + '\0' : name + "/\n";
            name = place;
        }
        else
        {
            name += '/';
        }
        names.push_back(name);
        sizes.push_back(getWholeSize(file.size));
    }

    NLibraryIndex index(ReadNames(files, input), std::move(sizes));
    std::vector<std::pair<QByteArray, QByteArray>> tables; // with their names
    if(isWindows)
    {
        index.RemoveDoubles();
    }
    if(isWindows || !index.IsEmpty())
    {
        tables.emplace_back("/", index.MakeTable(0));
    }
    if(isWindows)
    {
        tables.emplace_back("/", index.MakeWindowsTable(0));
    }
    if(!longNames.isEmpty())
    {
        tables.emplace_back("//", longNames);
    }
    quint64 firstFile = MAGIC.size();
    for(const auto& [name, table] : tables)
    {
        firstFile += getWholeSize(static_cast<quint64>(table.size()));
    }
    // Again, because now the positions of the files are known
    if(isWindows || !index.IsEmpty())
    {
        tables[0].second = index.MakeTable(firstFile);
    }
    if(isWindows)
    {
        tables[1].second = index.MakeWindowsTable(firstFile);
    }

    WriteStart(out);
    for(const auto& [name, table] : tables)
    {
        out.Write(MakeHeader(name, 0, false, static_cast<quint64>(table.size())) + table);
        Align(out);
    }
    for(qsizetype number = 0; number < files.size(); number++)
    {
        const NPackItem& file = files.at(number);
        out.Write(MakeHeader(names[static_cast<size_t>(number)], NTimeEncoder::ToUnix(file.modified), file.isExecutable, file.size));
        input.Copy(file, out);
        Align(out);
    }
}

}
