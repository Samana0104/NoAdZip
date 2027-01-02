#include "NMobiBook.h"

#include <QtEndian>

#include "NArchiveError.h"
#include "NByteParser.h"
#include "NDocumentFiles.h"
#include "NNameDecoder.h"
#include "NPalmDocBlock.h"
#include "NWordHuffman.h"

namespace NoAdZip
{

namespace
{

// Places in the header
constexpr quint64 HEADER_START = 16;
constexpr quint64 HEADER_SIZE_POS = 20;
constexpr quint64 PAGE_POS = 28;
constexpr quint64 VERSION_POS = 36;
constexpr quint64 TITLE_POS = 84;
constexpr quint64 PICTURE_POS = 108;
constexpr quint64 WORDS_POS = 112;
constexpr quint64 FLAGS_POS = 128;
constexpr quint64 FLOWS_POS = 192;
constexpr quint64 TAIL_POS = 240;
constexpr quint64 CHAPTERS_POS = 244;
constexpr quint64 FRAGMENTS_POS = 248;
constexpr quint64 PAGES_POS = 252;

constexpr quint32 NEW_VERSION = 8;
constexpr quint32 NEW_START = 121; // in the extra header

constexpr QByteArrayView LINK{ "kindle:" };

// Digits and letters, as in the links of a book
quint32 ReadBase32(const QByteArrayView text)
{
    constexpr int BASE = 32;
    bool isValid = false;
    const quint32 number = text.toUInt(&isValid, BASE);
    return isValid ? number : NMobiBook::NONE;
}

QByteArray Escape(const QString& text)
{
    const QByteArray bytes = text.toHtmlEscaped().toUtf8();
    return bytes;
}

}

NMobiBook::NMobiBook(const NPalmDatabase& database, const size_t first)
    : database(database)
    , first(first)
    , header(database.Read(first))
{
    constexpr quint32 UTF8 = 65001;
    constexpr quint32 HAS_VALUES = 0x40;
    constexpr quint32 MIN_VALUE = 8;
    if(!QByteArrayView(this->header).sliced(std::min<qsizetype>(HEADER_START, this->header.size())).startsWith("MOBI"))
    {
        ThrowDamaged();
    }
    this->version = GetNumber(VERSION_POS, 0);
    this->isUtf8 = GetNumber(PAGE_POS, 0) == UTF8;
    if((GetNumber(FLAGS_POS, 0) & HAS_VALUES) != 0)
    {
        NByteParser parser(this->header);
        parser.Seek(HEADER_START + GetNumber(HEADER_SIZE_POS, 0));
        if(parser.ReadBytes(sizeof(quint32)) != "EXTH")
        {
            return;
        }
        parser.Skip(sizeof(quint32));
        const quint32 count = parser.ReadBe32();
        for(quint32 index = 0; index < count && parser.GetLeft() >= MIN_VALUE; index++)
        {
            const quint32 kind = parser.ReadBe32();
            const quint32 size = parser.ReadBe32();
            if(size < MIN_VALUE)
            {
                break;
            }
            const QByteArray value = parser.ReadBytes(size - MIN_VALUE);
            QByteArray& all = this->values[kind];
            constexpr quint32 FIRST_TEXT = 100;
            constexpr quint32 LAST_TEXT = 113;
            all = !all.isEmpty() && kind >= FIRST_TEXT && kind <= LAST_TEXT ? all + "; " + value : value; // such as several authors
        }
    }
}

bool NMobiBook::IsNew() const
{
    return this->version >= NEW_VERSION;
}

size_t NMobiBook::GetFirstPicture() const
{
    const quint32 record = GetNumber(PICTURE_POS, NONE);
    return record == NONE ? this->database.GetRecords().size() : this->first + record;
}

QByteArray NMobiBook::GetValue(const quint32 kind) const
{
    const auto found = this->values.find(kind);
    const QByteArray value = found != this->values.end() ? found->second : QByteArray();
    return value;
}

std::optional<size_t> NMobiBook::GetNewStart() const
{
    const QByteArray value = GetValue(NEW_START);
    std::optional<size_t> start;
    if(value.size() == sizeof(quint32) && !IsNew())
    {
        const quint32 record = qFromBigEndian<quint32>(value.constData());
        start = record != NONE && record > this->first && record < this->database.GetRecords().size() ? std::optional<size_t>(record) : std::nullopt;
    }
    return start;
}

QString NMobiBook::GetInfo() const
{
    struct NKind
    {
        quint32 kind = 0;
        QLatin1StringView name;
    };
    constexpr quint32 NEW_TITLE = 503;
    static constexpr std::array KINDS{ NKind{ 100, QLatin1StringView("Author") }, NKind{ 108, QLatin1StringView("Contributor") }, NKind{ 101, QLatin1StringView("Publisher") }, NKind{ 106, QLatin1StringView("Date") }, NKind{ 524, QLatin1StringView("Language") }, NKind{ 105, QLatin1StringView("Subject") }, NKind{ 104, QLatin1StringView("ISBN") }, NKind{ 113, QLatin1StringView("ASIN") }, NKind{ 109, QLatin1StringView("Rights") }, NKind{ 103, QLatin1StringView("Description") } };
    QByteArray title = GetValue(NEW_TITLE);
    const quint32 titlePos = GetNumber(TITLE_POS, 0);
    const quint32 titleSize = GetNumber(TITLE_POS + sizeof(quint32), 0);
    if(title.isEmpty() && titlePos <= static_cast<quint64>(this->header.size()))
    {
        title = this->header.mid(titlePos, std::min<qsizetype>(titleSize, this->header.size()));
    }
    QString info = QStringLiteral("Title: ") + Decode(title) + QLatin1Char('\n');
    for(const NKind& kind : KINDS)
    {
        const QString value = Decode(GetValue(kind.kind));
        if(!value.isEmpty())
        {
            info += kind.name + QStringLiteral(": ") + value + QLatin1Char('\n');
        }
    }
    return info;
}

std::vector<NMobiBook::NPart> NMobiBook::MakeParts(const std::vector<QString>& pictures)
{
    const QByteArray text = ReadText();
    std::vector<NPart> parts = IsNew() ? MakeNew(text, pictures) : MakeOld(text, pictures);
    return parts;
}

quint32 NMobiBook::GetNumber(const quint64 pos, const quint32 other) const
{
    const quint64 size = static_cast<quint64>(this->header.size());
    const quint64 end = size < HEADER_SIZE_POS + sizeof(quint32) ? 0 : std::min<quint64>(size, HEADER_START + quint64{ qFromBigEndian<quint32>(this->header.constData() + HEADER_SIZE_POS) });
    return pos + sizeof(quint32) <= end ? qFromBigEndian<quint32>(this->header.constData() + pos) : other;
}

QString NMobiBook::Decode(const QByteArray& bytes) const
{
    const QString text = this->isUtf8 ? QString::fromUtf8(bytes) : NDocumentFiles::DecodePage(bytes, GetNumber(PAGE_POS, NNameDecoder::WESTERN));
    return text;
}

qsizetype NMobiBook::GetTailSize(const QByteArrayView record, const quint32 flags) const
{
    constexpr quint32 HAS_LETTER = 1; // the rest of a letter that the record cuts
    constexpr int MAX_BYTES = 4;
    constexpr quint8 IS_FIRST = 0x80;
    qsizetype size = 0;
    for(quint32 bits = flags >> 1; bits != 0; bits &= bits - 1)
    {
        // The size is at the end, 7 bits in each byte.
        quint32 number = 0;
        const QByteArrayView left = record.chopped(size);
        for(int index = 0; index < std::min<qsizetype>(MAX_BYTES, left.size()); index++)
        {
            const quint8 byte = static_cast<quint8>(left[left.size() - 1 - index]);
            number |= static_cast<quint32>(byte & 0x7F) << (7 * index);
            if((byte & IS_FIRST) != 0)
            {
                break;
            }
        }
        size += number;
        if(size > record.size())
        {
            ThrowDamaged();
        }
    }
    if((flags & HAS_LETTER) != 0 && size < record.size())
    {
        size += (static_cast<quint8>(record[record.size() - 1 - size]) & 3) + 1;
    }
    return std::min(size, record.size());
}

QByteArray NMobiBook::ReadText() const
{
    constexpr quint16 PLAIN = 1;
    constexpr quint16 PALM = 2;
    constexpr quint16 WORDS = 0x4448;
    constexpr qsizetype MAX_RECORD = 64 * 1024;
    NByteParser parser(this->header);
    const quint16 method = parser.ReadBe16();
    parser.Skip(sizeof(quint16));
    const quint32 size = parser.ReadBe32();
    const quint16 count = parser.ReadBe16();
    parser.Skip(sizeof(quint16)); // size of the parts
    if(parser.ReadBe16() != 0)
    {
        ThrowUnsupported(QStringLiteral("Kindle DRM"));
    }
    if(count >= this->database.GetRecords().size() - this->first)
    {
        ThrowDamaged();
    }
    std::unique_ptr<NWordHuffman> words;
    if(method == WORDS)
    {
        const quint32 start = GetNumber(WORDS_POS, 0);
        const quint32 wordRecords = GetNumber(WORDS_POS + sizeof(quint32), 0);
        words = std::make_unique<NWordHuffman>(this->database.Read(this->first + start));
        for(quint32 index = 1; index < std::min<quint32>(wordRecords, static_cast<quint32>(this->database.GetRecords().size())); index++)
        {
            words->AddPhrases(this->database.Read(this->first + start + index));
        }
    }
    else if(method != PLAIN && method != PALM)
    {
        ThrowUnsupported(QStringLiteral("MOBI %1").arg(method));
    }
    constexpr quint32 TAIL_MASK = 0xFFFF;
    const quint32 flags = GetNumber(TAIL_POS, 0) & TAIL_MASK;
    QByteArray text;
    for(quint16 index = 1; index <= count; index++)
    {
        const QByteArray record = this->database.Read(this->first + index);
        const QByteArrayView packed = QByteArrayView(record).chopped(GetTailSize(record, flags));
        text += words ? words->Unpack(packed, MAX_RECORD) : method == PALM ? NPalmDocBlock::Unpack(packed, MAX_RECORD)
                                                                           : packed.toByteArray();
    }
    text.truncate(std::min<qsizetype>(text.size(), size));
    return text;
}

std::vector<NMobiBook::NPart> NMobiBook::MakeOld(QByteArray text, const std::vector<QString>& pictures)
{
    constexpr QByteArrayView PLACE{ "filepos=" };
    constexpr QByteArrayView PICTURE{ "recindex=" };
    NPage page;
    page.path = QStringLiteral("text.html");
    page.text = std::move(text);
    this->pages.push_back(std::move(page));
    const QByteArray& all = this->pages.front().text;
    // The value of an attribute, and where it ends
    const auto readNumber = [&all](qsizetype& pos)
    {
        const bool hasQuote = pos < all.size() && (all[pos] == '"' || all[pos] == '\'');
        pos += hasQuote ? 1 : 0;
        quint64 number = 0;
        constexpr quint64 MAX_NUMBER = 1ULL << 40;
        for(; pos < all.size() && all[pos] >= '0' && all[pos] <= '9' && number < MAX_NUMBER; pos++)
        {
            number = number * 10 + static_cast<quint64>(all[pos] - '0');
        }
        pos += hasQuote && pos < all.size() ? 1 : 0;
        return number;
    };
    for(qsizetype pos = all.indexOf(PLACE); pos >= 0; pos = all.indexOf(PLACE, pos))
    {
        const qsizetype start = pos;
        pos += PLACE.size();
        const QByteArray link = LinkTo(readNumber(pos));
        this->pages.front().changes.push_back({ start, pos - start, "href=\"" + link + '"' });
    }
    for(qsizetype pos = all.indexOf(PICTURE); pos >= 0; pos = all.indexOf(PICTURE, pos))
    {
        qsizetype start = pos;
        pos += PICTURE.size();
        const quint64 number = readNumber(pos);
        const bool isMedia = QByteArrayView(all).first(start).endsWith("media");
        start -= isMedia ? 5 : 0;
        if(number < pictures.size() && !pictures[number].isEmpty() && (isMedia || all[start - (start > 0 ? 1 : 0)] == ' '))
        {
            this->pages.front().changes.push_back({ start, pos - start, "src=\"" + pictures[number].toUtf8() + '"' });
        }
    }
    const std::vector<NChapter> chapters = ReadChapters();
    // Browsers have to know the letters.
    const qsizetype head = all.left(1024).toLower().indexOf("<head>");
    this->pages.front().changes.push_back({ head < 0 ? 0 : head + 6, 0, this->isUtf8 ? "<meta charset=\"utf-8\">" : "<meta charset=\"windows-1252\">" });

    std::vector<NPart> parts;
    parts.push_back({ this->pages.front().path, Apply(all, this->pages.front().changes) });
    if(!chapters.empty())
    {
        parts.push_back({ QStringLiteral("contents.html"), MakeContents(chapters) });
    }
    return parts;
}

std::vector<NMobiBook::NPart> NMobiBook::MakeNew(const QByteArray& text, const std::vector<QString>& pictures)
{
    constexpr quint32 MAX_FLOWS = 100'000;
    // The text holds the pages first, and then styles and others.
    std::vector<QByteArray> parts;
    const quint32 flowRecord = GetNumber(FLOWS_POS, NONE);
    const QByteArray table = flowRecord == NONE ? QByteArray() : this->database.Read(this->first + flowRecord);
    if(table.startsWith("FDST"))
    {
        NByteParser parser(table);
        parser.Skip(sizeof(quint32));
        const quint32 start = parser.ReadBe32();
        const quint32 count = parser.ReadBe32();
        parser.Seek(start);
        for(quint32 index = 0; index < std::min(count, MAX_FLOWS); index++)
        {
            const quint32 from = parser.ReadBe32();
            const quint32 to = parser.ReadBe32();
            if(from > to || from > static_cast<quint64>(text.size()))
            {
                ThrowDamaged();
            }
            parts.push_back(text.mid(from, to - from));
        }
    }
    CutPages(parts.empty() ? text : parts.front());
    this->flows.resize(std::max<size_t>(parts.size(), 1));
    for(size_t index = 1; index < parts.size(); index++)
    {
        const bool isPicture = parts[index].left(1024).contains("<svg");
        this->flows[index] = QStringLiteral("%1%2.%3").arg(isPicture ? QStringLiteral("images/drawing") : QStringLiteral("styles/style")).arg(index, 5, 10, QLatin1Char('0')).arg(isPicture ? QStringLiteral("svg") : QStringLiteral("css"));
    }
    for(NPage& page : this->pages)
    {
        FixLinks(page, pictures);
    }
    const std::vector<NChapter> chapters = ReadChapters();
    std::vector<NPart> files;
    for(size_t index = 1; index < parts.size(); index++)
    {
        NPage flow;
        flow.path = this->flows[index];
        flow.text = parts[index];
        FixLinks(flow, pictures);
        files.push_back({ flow.path, Apply(flow.text, flow.changes) });
    }
    for(NPage& page : this->pages)
    {
        files.push_back({ page.path, Apply(page.text, page.changes) });
    }
    if(!chapters.empty())
    {
        files.push_back({ QStringLiteral("contents.html"), MakeContents(chapters) });
    }
    return files;
}

// Each page has a frame, and fragments that belong into it. They follow the frame in the text.
void NMobiBook::CutPages(const QByteArray& text)
{
    constexpr quint8 TAG_COUNT = 1;
    constexpr quint8 TAG_PLACE = 6; // the start and the size
    const quint32 pageRecord = GetNumber(PAGES_POS, NONE);
    const quint32 fragmentRecord = GetNumber(FRAGMENTS_POS, NONE);
    const auto addPage = [this](const qsizetype start, const QByteArray& data)
    {
        NPage page;
        page.path = QStringLiteral("text/page%1.html").arg(this->pages.size() + 1, 5, 10, QLatin1Char('0'));
        page.start = start;
        page.text = data;
        this->pages.push_back(std::move(page));
    };
    if(pageRecord == NONE)
    {
        addPage(0, text);
        return;
    }
    const NMobiIndex index(this->database, this->first + pageRecord);
    std::vector<NMobiIndex::NEntry> pieces;
    if(fragmentRecord != NONE)
    {
        pieces = NMobiIndex(this->database, this->first + fragmentRecord).GetEntries();
    }
    size_t piece = 0;
    for(const NMobiIndex::NEntry& entry : index.GetEntries())
    {
        const qsizetype start = entry.Get(TAG_PLACE).value_or(0);
        const qsizetype size = entry.Get(TAG_PLACE, 1).value_or(0);
        if(start > text.size() || size > text.size() - start)
        {
            ThrowDamaged();
        }
        QByteArray page = text.sliced(start, size);
        qsizetype pos = start + size;
        for(quint32 count = entry.Get(TAG_COUNT).value_or(0); count > 0 && piece < pieces.size(); count--, piece++)
        {
            const quint64 place = pieces[piece].name.toULongLong();
            const qsizetype pieceSize = pieces[piece].Get(TAG_PLACE, 1).value_or(0);
            if(place < static_cast<quint64>(start) || place - static_cast<quint64>(start) > static_cast<quint64>(page.size()) || pieceSize > text.size() - pos)
            {
                ThrowDamaged();
            }
            page.insert(static_cast<qsizetype>(place) - start, QByteArrayView(text).sliced(pos, pieceSize));
            pos += pieceSize;
            this->fragments.push_back(place);
        }
        addPage(start, page);
    }
}

void NMobiBook::FixLinks(NPage& page, const std::vector<QString>& pictures)
{
    constexpr QByteArrayView PLACE{ "pos:fid:" };
    constexpr QByteArrayView OFFSET{ ":off:" };
    constexpr QByteArrayView PICTURE{ "embed:" };
    constexpr QByteArrayView FLOW{ "flow:" };
    constexpr qsizetype MAX_LINK = 256;
    const QByteArrayView all(page.text);
    for(qsizetype pos = all.indexOf(LINK); pos >= 0; pos = all.indexOf(LINK, pos + 1))
    {
        const QByteArrayView rest = all.sliced(pos, std::min(MAX_LINK, all.size() - pos));
        const auto end = std::ranges::find_if(rest, [](const char letter)
                                              {
                                                  constexpr QByteArrayView ENDS{ "\"') <>;\r\n" };
                                                  return ENDS.contains(letter);
                                              });
        const QByteArrayView link = rest.first(end - rest.begin());
        const QByteArrayView target = link.sliced(LINK.size());
        const qsizetype mark = target.indexOf('?');
        const QByteArrayView name = mark < 0 ? target : target.first(mark);
        QByteArray path;
        if(name.startsWith(PLACE))
        {
            const QByteArrayView place = name.sliced(PLACE.size());
            const qsizetype middle = place.indexOf(OFFSET);
            if(middle > 0)
            {
                path = LinkToFragment(ReadBase32(place.first(middle)), ReadBase32(place.sliced(middle + OFFSET.size())));
                path = path.isEmpty() ? path : "../" + path;
            }
        }
        else if(name.startsWith(PICTURE))
        {
            const quint32 number = ReadBase32(name.sliced(PICTURE.size()));
            path = number < pictures.size() && !pictures[number].isEmpty() ? "../" + pictures[number].toUtf8() : QByteArray();
        }
        else if(name.startsWith(FLOW))
        {
            const quint32 number = ReadBase32(name.sliced(FLOW.size()));
            path = number > 0 && number < this->flows.size() ? "../" + this->flows[number].toUtf8() : QByteArray();
        }
        if(!path.isEmpty())
        {
            page.changes.push_back({ pos, link.size(), path });
        }
    }
}

QByteArray NMobiBook::LinkTo(const quint64 pos)
{
    constexpr qsizetype MAX_TAG = 4096;
    const auto known = this->links.find(pos);
    if(known != this->links.end())
    {
        return known->second;
    }
    // The last page that starts before the place
    const auto after = std::ranges::upper_bound(this->pages, pos, {}, [](const NPage& page)
                                                {
                                                    return static_cast<quint64>(page.start);
                                                });
    QByteArray link;
    if(after != this->pages.begin())
    {
        NPage& page = *std::prev(after);
        qsizetype place = static_cast<qsizetype>(std::min<quint64>(pos - static_cast<quint64>(page.start), static_cast<quint64>(page.text.size())));
        // A mark inside of a tag would break it.
        const QByteArrayView before = QByteArrayView(page.text).sliced(std::max<qsizetype>(0, place - MAX_TAG), std::min(place, MAX_TAG));
        const qsizetype open = before.lastIndexOf('<');
        if(open >= 0 && open > before.lastIndexOf('>'))
        {
            place -= before.size() - open;
        }
        const QByteArray name = "place" + QByteArray::number(pos);
        page.changes.push_back({ place, 0, "<a id=\"" + name + "\"></a>" });
        link = (IsNew() ? page.path.toUtf8() : QByteArray()) + '#' + name;
    }
    this->links.emplace(pos, link);
    return link;
}

QByteArray NMobiBook::LinkToFragment(const quint32 number, const quint32 offset)
{
    const QByteArray link = number < this->fragments.size() && offset != NONE ? LinkTo(this->fragments[number] + offset) : QByteArray();
    return link;
}

std::vector<NMobiBook::NChapter> NMobiBook::ReadChapters()
{
    constexpr quint8 TAG_PLACE = 1;
    constexpr quint8 TAG_LABEL = 3;
    constexpr quint8 TAG_DEPTH = 4;
    constexpr quint8 TAG_FRAGMENT = 6; // its number and the offset
    std::vector<NChapter> chapters;
    const quint32 record = GetNumber(CHAPTERS_POS, NONE);
    if(record == NONE || !this->database.Read(this->first + record).startsWith("INDX"))
    {
        return chapters;
    }
    try
    {
        const NMobiIndex index(this->database, this->first + record);
        for(const NMobiIndex::NEntry& entry : index.GetEntries())
        {
            NChapter chapter;
            chapter.title = Decode(index.GetLabel(entry.Get(TAG_LABEL).value_or(0)));
            chapter.depth = entry.Get(TAG_DEPTH).value_or(0);
            const std::optional<quint32> fragment = entry.Get(TAG_FRAGMENT);
            const std::optional<quint32> place = entry.Get(TAG_PLACE);
            if(IsNew() && fragment)
            {
                chapter.link = LinkToFragment(*fragment, entry.Get(TAG_FRAGMENT, 1).value_or(0));
            }
            else if(place)
            {
                chapter.link = LinkTo(*place);
            }
            chapters.push_back(std::move(chapter));
        }
    }
    catch(const NArchiveError& error)
    {
        // The pages can be read without the list.
        if(error.GetKind() != NArchiveErrorKind::DAMAGED)
        {
            throw;
        }
        chapters.clear();
    }
    return chapters;
}

QByteArray NMobiBook::Apply(const QByteArray& text, std::vector<NChange>& changes)
{
    std::ranges::stable_sort(changes, {}, &NChange::pos);
    QByteArray result;
    qsizetype done = 0;
    for(const NChange& change : changes)
    {
        if(change.pos < done) // inside of another change
        {
            continue;
        }
        result += QByteArrayView(text).sliced(done, change.pos - done);
        result += change.text;
        done = change.pos + change.size;
    }
    result += QByteArrayView(text).sliced(done);
    return result;
}

QByteArray NMobiBook::MakeContents(const std::vector<NChapter>& chapters) const
{
    constexpr quint32 MAX_DEPTH = 16;
    constexpr quint32 INDENT = 2;
    QByteArray page = "<!DOCTYPE html>\n<html>\n<head><meta charset=\"utf-8\"></head>\n<body>\n";
    for(const NChapter& chapter : chapters)
    {
        const QByteArray title = Escape(chapter.title);
        const QByteArray link = IsNew() || chapter.link.isEmpty() ? chapter.link : "text.html" + chapter.link;
        page += "<p style=\"margin-left: " + QByteArray::number(std::min(chapter.depth, MAX_DEPTH) * INDENT) + "em\">";
        page += link.isEmpty() ? title : "<a href=\"" + link + "\">" + title + "</a>";
        page += "</p>\n";
    }
    return page + "</body>\n</html>\n";
}

}
