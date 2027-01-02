#include "NUueFormat.h"

#include <QFileInfo>

#include "NArchiveError.h"
#include "NBase64Source.h"
#include "NFileSource.h"
#include "NGamePack.h"
#include "NNameDecoder.h"
#include "NPackedReader.h"
#include "NUnixMode.h"
#include "NUuDecoder.h"

namespace NoAdZip
{

namespace
{

struct NUueItem
{
    NUuKind kind = NUuKind::UU;
    quint32 mode = 0;
    QByteArray name;
};

// Reads the lines of a text file.
class NLineReader final
{
public:
    explicit NLineReader(const NFileReader& file)
        : file(file)
    {
    }

    // Returns nullopt at the end of the file.
    [[nodiscard]] std::optional<QByteArray> ReadLine()
    {
        constexpr size_t READ_SIZE = 256 * 1024;
        qsizetype end = this->buffer.indexOf('\n', this->position);
        while(end < 0)
        {
            this->buffer.remove(0, this->position);
            this->bufferOffset += static_cast<quint64>(this->position);
            this->position = 0;
            const QByteArray more = this->file.Peek(this->bufferOffset + static_cast<quint64>(this->buffer.size()), READ_SIZE);
            const bool isLast = more.isEmpty() || this->buffer.size() > static_cast<qsizetype>(READ_SIZE); // lines are never that long
            if(isLast)
            {
                return std::nullopt;
            }
            this->buffer += more;
            end = this->buffer.indexOf('\n');
        }
        QByteArray line = this->buffer.sliced(this->position, end - this->position);
        if(line.endsWith('\r'))
        {
            line.chop(1);
        }
        this->position = end + 1;
        return line;
    }

    // The offset of the next line in the file
    [[nodiscard]] quint64 GetOffset() const
    {
        return this->bufferOffset + static_cast<quint64>(this->position);
    }

private:
    const NFileReader& file;
    QByteArray buffer;
    quint64 bufferOffset = 0;
    qsizetype position = 0;
};

// A file for news groups, which can be cut into parts
struct NYencFile
{
    struct NPart
    {
        quint64 begin = 0; // in the file, starting with 1
        quint64 size = 0;
        NExtent lines; // where the lines are
    };
    quint64 size = 0;
    std::optional<quint32> crc;
    std::vector<NPart> parts;
};

// The value behind a name such as "size="
QByteArray GetValue(const QByteArray& line, const QByteArray& name)
{
    const qsizetype start = line.indexOf(' ' + name + '=');
    const qsizetype valueStart = start + name.size() + 2;
    const qsizetype end = start < 0 || name == "name" ? -1 : line.indexOf(' ', valueStart); // A name can have spaces.
    const QByteArray value = start < 0 ? QByteArray() : line.sliced(valueStart, (end < 0 ? line.size() : end) - valueStart).trimmed();
    return value;
}

// Letters without marks are only known by the name of the file.
bool IsPlainBase64(const NFileReader& file)
{
    constexpr size_t HEAD_SIZE = 4096;
    const QString suffix = QFileInfo(file.GetPath()).suffix().toLower();
    const QByteArray head = file.Peek(0, HEAD_SIZE);
    const bool isBase64 = (suffix == QStringLiteral("b64") || suffix == QStringLiteral("base64")) && !head.startsWith("begin-base64 ") && !head.trimmed().isEmpty() && NBase64Source::IsText(head);
    return isBase64;
}

// "begin 644 name" or "begin-base64 644 name"
std::optional<NUueItem> ParseBegin(const QByteArray& line)
{
    const bool isBase64 = line.startsWith("begin-base64 ");
    if(!isBase64 && !line.startsWith("begin "))
    {
        return std::nullopt;
    }
    const qsizetype modeStart = line.indexOf(' ') + 1;
    const qsizetype modeEnd = line.indexOf(' ', modeStart);
    if(modeEnd < 0)
    {
        return std::nullopt;
    }
    bool isNumber = false;
    NUueItem item;
    item.kind = isBase64 ? NUuKind::BASE64 : NUuKind::UU;
    item.mode = line.sliced(modeStart, modeEnd - modeStart).toUInt(&isNumber, 8);
    item.name = line.sliced(modeEnd + 1).trimmed();
    return isNumber && modeEnd - modeStart >= 3 && !item.name.isEmpty() ? std::optional(item) : std::nullopt;
}

}

QStringList NUueFormat::GetSuffixes() const
{
    return { QStringLiteral("uue"), QStringLiteral("uu"), QStringLiteral("xxe"), QStringLiteral("xx"), QStringLiteral("b64"), QStringLiteral("base64"), QStringLiteral("yenc"), QStringLiteral("ync") };
}

bool NUueFormat::IsMatch(const NFileReader& file) const
{
    constexpr quint64 MAX_SEARCH = 64 * 1024; // mail headers can come first
    if(IsPlainBase64(file))
    {
        return true;
    }
    NLineReader lines(file);
    bool isMatch = false;
    while(!isMatch && lines.GetOffset() < MAX_SEARCH)
    {
        const std::optional<QByteArray> line = lines.ReadLine();
        if(!line || line->contains('\0'))
        {
            break;
        }
        const std::optional<NUueItem> item = ParseBegin(*line);
        if(item)
        {
            const std::optional<QByteArray> next = lines.ReadLine();
            isMatch = next && (NUuDecoder::IsEnd(*next, item->kind) || NUuDecoder::DecodeLine(*next, item->kind).has_value() || NUuDecoder::DecodeLine(*next, NUuKind::XX).has_value());
        }
        isMatch = isMatch || (line->startsWith("=ybegin ") && !GetValue(*line, "name").isEmpty());
    }
    return isMatch;
}

NArchiveReaderPtr NUueFormat::Open(const NFileReaderPtr& file) const
{
    constexpr size_t MAX_PARTS = 1'000'000;
    auto reader = std::make_unique<NPackedReader>();
    if(IsPlainBase64(*file))
    {
        NArchiveEntry entry;
        entry.path = QFileInfo(file->GetPath()).completeBaseName();
        entry.size = NArchiveEntry::UNKNOWN_SIZE;
        reader->AddFile(std::move(entry), std::nullopt, std::nullopt, [file]
                        {
                            NSourcePtr source = std::make_unique<NBase64Source>(std::make_unique<NFileSource>(file, 0, file->GetSize()));
                            return source;
                        });
        return reader;
    }

    const QString suffix = QFileInfo(file->GetPath()).suffix().toLower();
    const bool isXx = suffix == QStringLiteral("xxe") || suffix == QStringLiteral("xx");
    std::map<QByteArray, NYencFile> newsFiles;
    size_t partCount = 0;
    NLineReader lines(*file);
    while(const std::optional<QByteArray> line = lines.ReadLine())
    {
        if(line->startsWith("=ybegin "))
        {
            NYencFile& news = newsFiles[GetValue(*line, "name")];
            NYencFile::NPart part;
            news.size = GetValue(*line, "size").toULongLong();
            part.begin = 1;
            part.size = news.size;
            quint64 start = lines.GetOffset();
            std::optional<QByteArray> next = lines.ReadLine();
            if(next && next->startsWith("=ypart "))
            {
                part.begin = GetValue(*next, "begin").toULongLong();
                part.size = GetValue(*next, "end").toULongLong() + 1 - part.begin;
                start = lines.GetOffset();
                next = lines.ReadLine();
            }
            quint64 end = start;
            while(next && !NUuDecoder::IsEnd(*next, NUuKind::YENC))
            {
                end = lines.GetOffset();
                next = lines.ReadLine();
            }
            part.lines = { start, end - start };
            bool isValid = false;
            const quint32 crc = next ? GetValue(*next, "crc32").toUInt(&isValid, 16) : 0;
            news.crc = isValid ? std::optional(crc) : news.crc;
            news.parts.push_back(part);
            partCount++;
            if(partCount > MAX_PARTS)
            {
                ThrowDamaged();
            }
            continue;
        }
        std::optional<NUueItem> item = ParseBegin(*line);
        if(!item)
        {
            continue;
        }
        item->kind = item->kind == NUuKind::UU && isXx ? NUuKind::XX : item->kind;
        const quint64 start = lines.GetOffset();
        qint64 size = 0;
        bool isInData = true;
        bool isFirst = true;
        while(isInData)
        {
            const std::optional<QByteArray> dataLine = lines.ReadLine();
            if(isFirst && dataLine && item->kind == NUuKind::UU && !NUuDecoder::DecodeLine(*dataLine, NUuKind::UU) && !NUuDecoder::IsEnd(*dataLine, item->kind))
            {
                item->kind = NUuKind::XX; // It has the same first line.
            }
            isFirst = false;
            isInData = dataLine && !NUuDecoder::IsEnd(*dataLine, item->kind);
            const std::optional<QByteArray> data = isInData ? NUuDecoder::DecodeLine(*dataLine, item->kind) : std::nullopt;
            isInData = data.has_value();
            size += isInData ? data->size() : 0;
        }
        NArchiveEntry entry;
        entry.path = NNameDecoder::Decode(item->name);
        entry.size = size;
        entry.isExecutable = NUnixMode(item->mode).IsExecutable();
        reader->AddFile(std::move(entry), std::nullopt, std::nullopt, [file, start, kind = item->kind]
                        {
                            NSourcePtr source = std::make_unique<NUuDecoder>(MakeInput(std::make_unique<NFileSource>(file, start, file->GetSize() - start)), kind);
                            return source;
                        });
    }
    for(auto& [name, news] : newsFiles)
    {
        std::ranges::sort(news.parts, {}, &NYencFile::NPart::begin);
        std::vector<NExtent> extents;
        quint64 next = 1;
        for(const NYencFile::NPart& part : news.parts)
        {
            if(part.begin < next || part.size > news.size) // the same part again
            {
                continue;
            }
            if(part.begin > next)
            {
                break;
            }
            extents.push_back(part.lines);
            next += part.size;
        }
        const bool isComplete = next == news.size + 1;
        const auto lineFile = std::make_shared<NFileReader>(file, extents);
        NArchiveEntry entry;
        entry.path = NGamePack::CleanPath(NNameDecoder::Decode(name));
        entry.size = static_cast<qint64>(news.size);
        reader->AddFile(std::move(entry), news.size, news.crc, [lineFile, isComplete]
                        {
                            if(!isComplete)
                            {
                                throw NArchiveError(NArchiveErrorKind::MISSING_VOLUME);
                            }
                            NSourcePtr source = std::make_unique<NUuDecoder>(MakeInput(std::make_unique<NFileSource>(lineFile, 0, lineFile->GetSize())), NUuKind::YENC);
                            return source;
                        });
    }
    return reader;
}

}
