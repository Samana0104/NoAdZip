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
