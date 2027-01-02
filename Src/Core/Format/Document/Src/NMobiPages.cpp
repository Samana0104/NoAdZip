#include "NMobiPages.h"

#include <QDir>
#include <QStringDecoder>
#include <QUrl>

#include "NNameDecoder.h"

namespace NoAdZip
{

namespace
{

bool IsSpace(const char letter)
{
    return letter == ' ' || letter == '\t' || letter == '\r' || letter == '\n' || letter == '\f';
}

// The place after the end of a tag, which can hold '>' in quotes
qsizetype FindTagEnd(const QByteArrayView page, const qsizetype start)
{
    char quote = '\0';
    for(qsizetype pos = start; pos < page.size(); pos++)
    {
        const char letter = page[pos];
        if(quote != '\0')
        {
            quote = letter == quote ? '\0' : quote;
        }
        else if(letter == '"' || letter == '\'')
        {
            quote = letter;
        }
        else if(letter == '>')
        {
            return pos + 1;
        }
    }
    return page.size();
}

QString DecodePage(const QByteArray& data)
{
    const std::optional<QStringConverter::Encoding> encoding = QStringConverter::encodingForData(data);
    QStringDecoder decoder(encoding.value_or(QStringConverter::Utf8), QStringConverter::Flag::Stateless);
    QString text = decoder.decode(data);
    if(decoder.hasError())
    {
        text = NNameDecoder::Decode(data);
    }
    return text;
}

}

NMobiPages::NMobiPages(const QStringList& pictures)
{
    for(const QString& path : pictures)
    {
        this->pictures.insert(QDir::cleanPath(path), static_cast<int>(this->pictures.size()) + 1);
    }
}

void NMobiPages::Add(const QString& path, const QByteArray& data)
{
    const QString all = DecodePage(data);
    const bool isPlain = path.endsWith(QStringLiteral(".txt"), Qt::CaseInsensitive);
    QByteArray page = all.toUtf8();
    if(isPlain)
    {
        page.clear();
        for(const QString& line : all.split(QLatin1Char('\n')))
        {
            page += "<p>" + line.trimmed().toHtmlEscaped().toUtf8() + "</p>\n";
        }
    }
    const qsizetype lastSize = this->text.size();
    AddPage(QDir::cleanPath(path), page);
    if(this->text.size() > lastSize)
    {
        this->text += "<mbp:pagebreak/>";
    }
}

QString NMobiPages::GetTitle() const
{
    return this->title;
}

QByteArray NMobiPages::Finish()
{
    for(const NLink& link : this->links)
    {
        const auto place = this->places.constFind(link.target);
        const auto page = this->places.constFind(link.target.section(QLatin1Char('#'), 0, 0));
        const qsizetype pos = place != this->places.constEnd() ? *place : page != this->places.constEnd() ? *page
                                                                                                          : 0;
        this->text.replace(link.pos, NUMBER_SIZE, QByteArray::number(pos).rightJustified(NUMBER_SIZE, '0'));
    }
    this->links.clear();
    return this->text + "</body></html>";
}

void NMobiPages::AddPage(const QString& path, QByteArray page)
{
    const QByteArray lower = page.toLower();
    const qsizetype titleStart = lower.indexOf("<title>");
    const qsizetype titleEnd = lower.indexOf("</title>");
    if(this->title.isEmpty() && titleStart >= 0 && titleEnd > titleStart)
    {
        constexpr qsizetype TAG_SIZE = 7;
        this->title = QString::fromUtf8(page.sliced(titleStart + TAG_SIZE, titleEnd - titleStart - TAG_SIZE)).simplified();
    }
    const qsizetype bodyStart = lower.indexOf("<body");
    const qsizetype bodyEnd = lower.lastIndexOf("</body");
    const qsizetype start = bodyStart < 0 ? 0 : FindTagEnd(page, bodyStart);
    const QByteArrayView body = QByteArrayView(page).sliced(start, std::max<qsizetype>(0, (bodyEnd < start ? page.size() : bodyEnd) - start));
    this->places.insert(path, this->text.size());
    for(qsizetype pos = 0; pos < body.size();)
    {
        const qsizetype tag = body.indexOf('<', pos);
        this->text += body.sliced(pos, (tag < 0 ? body.size() : tag) - pos);
        if(tag < 0)
        {
            break;
        }
        const bool isComment = body.sliced(tag).startsWith("<!--");
        const qsizetype commentEnd = isComment ? body.indexOf("-->", tag) : -1;
        pos = isComment ? (commentEnd < 0 ? body.size() : commentEnd + 3) : FindTagEnd(body, tag);
        if(!isComment)
        {
            AddTag(path, body.sliced(tag, pos - tag));
        }
    }
}

void NMobiPages::AddTag(const QString& path, const QByteArrayView tag)
{
    const qsizetype start = this->text.size();
    qsizetype done = 0;
    for(const NAttribute& attribute : ReadAttributes(tag))
    {
        if(attribute.name == "id" || (attribute.name == "name" && tag.startsWith("<a")))
        {
            this->places.insert(path + QLatin1Char('#') + QString::fromUtf8(attribute.value), start);
            continue;
        }
        const bool isPicture = attribute.name == "src" && tag.size() > 4 && tag.first(4).toByteArray().toLower() == "<img";
        const bool isLink = attribute.name == "href";
        const QString target = isPicture || isLink ? Resolve(path, attribute.value) : QString();
        if(target.isEmpty())
        {
            continue;
        }
        QByteArray change;
        if(isLink)
        {
            change = "filepos=";
            this->links.push_back({ this->text.size() + attribute.start - done + change.size(), target });
            change += QByteArray(NUMBER_SIZE, '0');
        }
        else
        {
            const int number = this->pictures.value(target, 0);
            if(number == 0)
            {
                continue;
            }
            change = "recindex=\"" + QByteArray::number(number).rightJustified(5, '0') + '"';
        }
        this->text += tag.sliced(done, attribute.start - done);
        this->text += change;
        done = attribute.end;
    }
    this->text += tag.sliced(done);
}

std::vector<NMobiPages::NAttribute> NMobiPages::ReadAttributes(const QByteArrayView tag)
{
    std::vector<NAttribute> attributes;
    qsizetype pos = 1;
    const auto skipWord = [&tag, &pos]
    {
        while(pos < tag.size() && !IsSpace(tag[pos]) && tag[pos] != '=' && tag[pos] != '>' && tag[pos] != '/')
        {
            pos++;
        }
    };
    const auto skipSpaces = [&tag, &pos]
    {
        while(pos < tag.size() && IsSpace(tag[pos]))
        {
            pos++;
        }
    };
    skipWord();
    while(pos < tag.size())
    {
        skipSpaces();
        NAttribute attribute;
        attribute.start = pos;
        skipWord();
        attribute.name = tag.sliced(attribute.start, pos - attribute.start).toByteArray().toLower();
        if(attribute.name.isEmpty())
        {
            pos++; // '/' or '>'
            continue;
        }
        skipSpaces();
        if(pos < tag.size() && tag[pos] == '=')
        {
            pos++;
            skipSpaces();
            const char quote = pos < tag.size() && (tag[pos] == '"' || tag[pos] == '\'') ? tag[pos] : '\0';
            pos += quote != '\0' ? 1 : 0;
            const qsizetype start = pos;
            while(pos < tag.size() && (quote != '\0' ? tag[pos] != quote : !IsSpace(tag[pos]) && tag[pos] != '>'))
            {
                pos++;
            }
            attribute.value = tag.sliced(start, pos - start).toByteArray();
            pos += quote != '\0' && pos < tag.size() ? 1 : 0;
            attribute.end = pos;
            attributes.push_back(std::move(attribute));
        }
    }
    return attributes;
}

// A path as in the list of files, with the mark after '#'. Empty for links to other places
QString NMobiPages::Resolve(const QString& path, const QByteArray& link)
{
    const QString all = QString::fromUtf8(QByteArray(link).replace("&amp;", "&"));
    const QString name = QUrl::fromPercentEncoding(all.section(QLatin1Char('#'), 0, 0).toUtf8());
    const QString mark = all.section(QLatin1Char('#'), 1);
    if(all.isEmpty() || name.contains(QLatin1Char(':')))
    {
        return QString();
    }
    const QString folder = path.contains(QLatin1Char('/')) ? path.section(QLatin1Char('/'), 0, -2) + QLatin1Char('/') : QString();
    const QString target = name.isEmpty() ? path : QDir::cleanPath(folder + name);
    return mark.isEmpty() ? target : target + QLatin1Char('#') + mark;
}

}
