#include "NCueSheet.h"

#include <QFileInfo>
#include <QRegularExpression>

#include "NFileReader.h"
#include "NNameDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr size_t MAX_TRACKS = 1000; // a CD has 99, but long recordings have more

}

const NCueSheet::NIndex* NCueSheet::NTrack::GetStart() const
{
    const auto found = std::ranges::find_if(this->indexes, [](const NIndex& index)
                                            {
                                                return index.number >= 1;
                                            });
    return found == this->indexes.end() ? nullptr : &*found;
}

NCueSheet NCueSheet::Parse(const QString& text)
{
    static const QRegularExpression FILE_LINE(QStringLiteral("^FILE\\s+(?:\"([^\"]+)\"|(.+?))\\s+(\\w+)$"), QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression TRACK_LINE(QStringLiteral("^TRACK\\s+(\\d+)\\s+([\\w/]+)$"), QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression INDEX_LINE(QStringLiteral("^INDEX\\s+(\\d+)\\s+(\\d+):(\\d+):(\\d+)$"), QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression TEXT_LINE(QStringLiteral("^(TITLE|PERFORMER)\\s+(?:\"(.*)\"|(.+))$"), QRegularExpression::CaseInsensitiveOption);
    NCueSheet sheet;
    for(const QString& untrimmed : text.split(QLatin1Char('\n')))
    {
        const QString line = untrimmed.trimmed();
        const QRegularExpressionMatch fileMatch = FILE_LINE.match(line);
        const QRegularExpressionMatch trackMatch = TRACK_LINE.match(line);
        const QRegularExpressionMatch indexMatch = INDEX_LINE.match(line);
        const QRegularExpressionMatch textMatch = TEXT_LINE.match(line);
        if(fileMatch.hasMatch())
        {
            sheet.files.push_back({ fileMatch.captured(1) + fileMatch.captured(2), fileMatch.captured(3).toUpper() });
        }
        else if(trackMatch.hasMatch() && sheet.tracks.size() < MAX_TRACKS)
        {
            sheet.tracks.push_back({ trackMatch.captured(1).toInt(), trackMatch.captured(2).toUpper(), {}, {}, {} });
        }
        else if(indexMatch.hasMatch() && !sheet.tracks.empty())
        {
            const quint64 seconds = indexMatch.captured(2).toUInt() * quint64{ 60 } + indexMatch.captured(3).toUInt();
            const size_t file = sheet.files.empty() ? 0 : sheet.files.size() - 1;
            sheet.tracks.back().indexes.push_back({ indexMatch.captured(1).toInt(), file, seconds * SECTORS_IN_SECOND + indexMatch.captured(4).toUInt() });
        }
        else if(textMatch.hasMatch())
        {
            const QString value = textMatch.captured(2) + textMatch.captured(3);
            const bool isTitle = textMatch.captured(1).startsWith(QLatin1Char('T'), Qt::CaseInsensitive);
            QString& albumText = isTitle ? sheet.title : sheet.artist;
            QString& target = sheet.tracks.empty() ? albumText : isTitle ? sheet.tracks.back().title
                                                                         : sheet.tracks.back().artist;
            target = value.trimmed();
        }
    }
    return sheet;
}

QString NCueSheet::MakeText() const
{
    const auto quote = [](QString value)
    {
        return QLatin1Char('"') + value.replace(QLatin1Char('"'), QLatin1Char('\'')).simplified() + QLatin1Char('"');
    };
    const auto addTexts = [&quote](QString& text, const QString& indent, const QString& name, const QString& person)
    {
        text += name.isEmpty() ? QString() : indent + QStringLiteral("TITLE ") + quote(name) + QStringLiteral("\r\n");
        text += person.isEmpty() ? QString() : indent + QStringLiteral("PERFORMER ") + quote(person) + QStringLiteral("\r\n");
    };
    const auto pad = [](quint64 value)
    {
        return QStringLiteral("%1").arg(value, 2, 10, QLatin1Char('0'));
    };
    QString text;
    addTexts(text, QString(), this->title, this->artist);
    size_t nextFile = 0;
    for(const NTrack& track : this->tracks)
    {
        // A file comes before the first track that starts in it.
        for(; nextFile < this->files.size() && !track.indexes.empty() && track.indexes.front().file >= nextFile; nextFile++)
        {
            text += QStringLiteral("FILE ") + quote(this->files[nextFile].name) + QLatin1Char(' ') + this->files[nextFile].kind + QStringLiteral("\r\n");
        }
        text += QStringLiteral("  TRACK ") + pad(static_cast<quint64>(track.number)) + QLatin1Char(' ') + track.kind + QStringLiteral("\r\n");
        addTexts(text, QStringLiteral("    "), track.title, track.artist);
        for(const NIndex& index : track.indexes)
        {
            constexpr quint64 SECTORS_IN_MINUTE = 60 * SECTORS_IN_SECOND;
            const QString time = pad(index.sector / SECTORS_IN_MINUTE) + QLatin1Char(':') + pad(index.sector % SECTORS_IN_MINUTE / SECTORS_IN_SECOND) + QLatin1Char(':') + pad(index.sector % SECTORS_IN_SECOND);
            text += QStringLiteral("    INDEX ") + pad(static_cast<quint64>(index.number)) + QLatin1Char(' ') + time + QStringLiteral("\r\n");
        }
    }
    return text;
}

QString NCueSheet::FindNeighbor(const QString& path)
{
    constexpr quint64 MAX_SIZE = 256 * 1024;
    const QFileInfo info(path);
    QString text;
    for(const QString& candidate : { info.path() + QLatin1Char('/') + info.completeBaseName() + QStringLiteral(".cue"), info.filePath() + QStringLiteral(".cue") })
    {
        if(text.isEmpty() && QFileInfo::exists(candidate))
        {
            const NFileReader list(candidate);
            text = list.GetSize() > MAX_SIZE ? QString() : NNameDecoder::Decode(list.Peek(0, MAX_SIZE));
        }
    }
    return text;
}

}
