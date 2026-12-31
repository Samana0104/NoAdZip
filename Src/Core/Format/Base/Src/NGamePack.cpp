#include "NGamePack.h"

#include <QFileInfo>

#include "NFileSource.h"
#include "NInflateDecoder.h"
#include "NMemorySource.h"
#include "NNameDecoder.h"

namespace NoAdZip
{

void NGamePack::CheckCount(quint64 count, quint64 itemSize, quint64 available)
{
    if(count > MAX_FILES || count * itemSize > available)
    {
        ThrowDamaged();
    }
}

QString NGamePack::CleanPath(const QByteArray& name)
{
    const QString path = CleanPath(NNameDecoder::Decode(name));
    return path;
}

QString NGamePack::CleanPath(QString name)
{
    name.replace(QLatin1Char('\\'), QLatin1Char('/'));
    QStringList parts;
    for(const QString& part : name.split(QLatin1Char('/'), Qt::SkipEmptyParts))
    {
        const bool isDrive = parts.isEmpty() && part.size() == 2 && part.at(1) == QLatin1Char(':');
        if(part != QLatin1StringView(".") && part != QLatin1StringView("..") && !isDrive)
        {
            parts.push_back(part);
        }
    }
    const QString path = parts.isEmpty() ? QStringLiteral("unnamed") : parts.join(QLatin1Char('/'));
    return path;
}

QByteArray NGamePack::ReadName(NByteParser& parser, quint64 size)
{
    const QByteArray field = parser.ReadBytes(size);
    const QByteArray name = field.split('\0').constFirst();
    return name;
}

void NGamePack::AddStored(NPackedReader& reader, const NFileReaderPtr& file, const QString& path, const NExtent& data, std::optional<quint32> crc)
{
    if(data.offset > file->GetSize() || data.size > file->GetSize() - data.offset)
    {
        ThrowDamaged();
    }
    NArchiveEntry entry;
    entry.path = path;
    entry.size = static_cast<qint64>(data.size);
    reader.AddFile(std::move(entry), data.size, crc, [file, data]
                   {
                       NSourcePtr source = std::make_unique<NFileSource>(file, data.offset, data.size);
                       return source;
                   });
}

void NGamePack::AddText(NPackedReader& reader, const QString& path, const QByteArray& data)
{
    AddMade(reader, path, data.size(), [data]
            {
                return data;
            });
}

void NGamePack::AddMade(NPackedReader& reader, const QString& path, qint64 size, std::function<QByteArray()> make)
{
    NArchiveEntry entry;
    entry.path = path;
    entry.size = size;
    const std::optional<quint64> streamSize = size == NArchiveEntry::UNKNOWN_SIZE ? std::nullopt : std::optional(static_cast<quint64>(size));
    reader.AddFile(std::move(entry), streamSize, std::nullopt, [make = std::move(make)]
                   {
                       NSourcePtr source = std::make_unique<NMemorySource>(make());
                       return source;
                   });
}

NSourcePtr NGamePack::OpenZlib(NSourcePtr source)
{
    constexpr quint8 METHOD_MASK = 0x0F;
    constexpr quint8 DEFLATE = 8;
    const NInputPtr input = MakeInput(std::move(source));
    const quint8 method = input->ReadU8();
    input->Skip(1);
    if((method & METHOD_MASK) != DEFLATE)
    {
        ThrowDamaged();
    }
    NSourcePtr result = std::make_unique<NInflateDecoder>(input);
    return result;
}

QByteArray NGamePack::ReadAll(NByteSource& source, quint64 maxSize)
{
    constexpr size_t STEP = 256 * 1024;
    QByteArray data;
    size_t count = 0;
    do
    {
        const qsizetype start = data.size();
        data.resize(start + static_cast<qsizetype>(STEP));
        count = source.ReadFully(reinterpret_cast<quint8*>(data.data()) + start, STEP);
        data.resize(start + static_cast<qsizetype>(count));
        if(static_cast<quint64>(data.size()) > maxSize)
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
    } while(count == STEP);
    return data;
}

QString NGamePack::GetNeighbor(const NFileReader& file, const QString& name)
{
    const QString last = QString(name).replace(QLatin1Char('\\'), QLatin1Char('/')).section(QLatin1Char('/'), -1);
    const QString path = QFileInfo(file.GetPath()).path() + QLatin1Char('/') + last;
    return path;
}

}
