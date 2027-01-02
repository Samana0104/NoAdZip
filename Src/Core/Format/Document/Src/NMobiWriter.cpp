#include "NMobiWriter.h"

#include <QFileInfo>
#include <QRandomGenerator>

#include "NArchiveError.h"
#include "NByteBuilder.h"
#include "NDataManager.h"
#include "NMobiPages.h"
#include "NPalmDocPacker.h"

namespace NoAdZip
{

namespace
{

constexpr QLatin1StringView TEXT("text");
constexpr QLatin1StringView PICTURES("pictures");
constexpr QLatin1StringView TITLE("title");
constexpr QLatin1StringView AUTHOR("author");
constexpr QLatin1StringView INFO("bookInfo");

constexpr quint32 NONE = 0xFFFFFFFF;

// Parts of a newer book that we have unpacked. The older form has no place for them.
constexpr std::array OTHERS{ QLatin1StringView("styles/*.css"), QLatin1StringView("images/drawing*.svg"), QLatin1StringView("fonts/font*.ttf"), QLatin1StringView("metadata.xml"), QLatin1StringView("source.zip"), QLatin1StringView("images/image*.mp4"), QLatin1StringView("images/image*.mp3") };

QByteArray ToBytes(const NByteBuilder& builder)
{
    const std::vector<quint8>& bytes = builder.GetBytes();
    return QByteArray(reinterpret_cast<const char*>(bytes.data()), static_cast<qsizetype>(bytes.size()));
}

// What the header has to know about the other records
struct NLayout
{
    quint32 textSize = 0;
    quint32 textCount = 0;
    quint32 pictureStart = 0;
    quint32 pictureCount = 0;
    std::optional<quint32> cover;
};

QByteArray MakeHeader(const NLayout& layout, const QByteArray& title, const QByteArray& author)
{
    constexpr quint16 PALM = 2;
    constexpr quint32 HEADER_START = 16;
    constexpr quint32 HEADER_SIZE = 232;
    constexpr quint32 BOOK = 2;
    constexpr quint32 UTF8 = 65001;
    constexpr quint32 VERSION = 6;
    constexpr quint32 HAS_VALUES = 0x50;
    constexpr quint32 HAS_LETTER = 1; // Records say how many bytes of the last letter follow.
    constexpr quint32 VALUE_HEAD = 8;
    constexpr quint32 KIND_AUTHOR = 100;
    constexpr quint32 KIND_COVER = 201;
    constexpr quint32 KIND_TITLE = 503;
    constexpr qsizetype ROOM = 2048; // Programs can change the values without moving the other records.

    NByteBuilder values;
    quint32 valueCount = 0;
    const auto addValue = [&values, &valueCount](const quint32 kind, const QByteArray& value)
    {
        values.AddBe(kind);
        values.AddBe(static_cast<quint32>(value.size()) + VALUE_HEAD);
        values.AddBytes(value);
        valueCount++;
    };
    if(!author.isEmpty())
    {
        addValue(KIND_AUTHOR, author);
    }
    if(layout.cover)
    {
        NByteBuilder number;
        number.AddBe(*layout.cover);
        addValue(KIND_COVER, ToBytes(number));
    }
    addValue(KIND_TITLE, title);
    const quint32 valuesSize = static_cast<quint32>(values.GetBytes().size()) + 12;
    const quint32 titlePos = HEADER_START + HEADER_SIZE + (valuesSize + 3) / 4 * 4;
    const quint32 lastPicture = layout.pictureStart + layout.pictureCount; // FLIS follows

    NByteBuilder header;
    const auto addMany = [&header](const quint32 value, const int count)
    {
        for(int index = 0; index < count; index++)
        {
            header.AddBe(value);
        }
    };
    header.AddBe(PALM);
    header.AddBe(quint16{ 0 });
    header.AddBe(layout.textSize);
    header.AddBe(static_cast<quint16>(layout.textCount));
    header.AddBe(static_cast<quint16>(NPalmDocPacker::PART_SIZE));
    header.AddBe(quint32{ 0 }); // no protection
    header.AddBytes("MOBI");
    header.AddBe(HEADER_SIZE);
    header.AddBe(BOOK);
    header.AddBe(UTF8);
    header.AddBe(QRandomGenerator::global()->generate());
    header.AddBe(VERSION);
    addMany(NONE, 10); // tables of dictionaries
    header.AddBe(layout.textCount + 1);
    header.AddBe(titlePos);
    header.AddBe(static_cast<quint32>(title.size()));
    addMany(0, 3); // languages
    header.AddBe(VERSION);
    header.AddBe(layout.pictureStart);
    addMany(0, 4); // phrases
    header.AddBe(HAS_VALUES);
    addMany(0, 8);
    addMany(NONE, 2); // no protection
    addMany(0, 5);
    header.AddBe(quint16{ 1 });
    header.AddBe(static_cast<quint16>(lastPicture - 1));
    header.AddBe(quint32{ 1 });
    header.AddBe(lastPicture + 1); // FCIS
    header.AddBe(quint32{ 1 });
    header.AddBe(lastPicture);
    header.AddBe(quint32{ 1 });
    addMany(0, 2);
    header.AddBe(NONE);
    header.AddBe(quint32{ 0 });
    addMany(NONE, 2);
    header.AddBe(HAS_LETTER);
    header.AddBe(NONE); // no list of chapters
    header.AddBytes("EXTH");
    header.AddBe(valuesSize);
    header.AddBe(valueCount);
    header.AddBytes(values.GetBytes());
    header.Pad(4);
    header.AddBytes(title);
    header.AddBytes(QByteArray(ROOM, '\0'));
    const QByteArray bytes = ToBytes(header);
    return bytes;
}

// Each record holds 4096 bytes. The rest of a letter that gets cut follows after them.
std::vector<QByteArray> PackText(const QByteArray& text)
{
    constexpr quint8 LETTER_MASK = 0xC0;
    constexpr quint8 LETTER_REST = 0x80;
    std::vector<QByteArray> records;
    for(qsizetype pos = 0; pos < text.size(); pos += NPalmDocPacker::PART_SIZE)
    {
        const qsizetype size = std::min(NPalmDocPacker::PART_SIZE, text.size() - pos);
        qsizetype rest = 0;
        while(pos + size + rest < text.size() && (static_cast<quint8>(text[pos + size + rest]) & LETTER_MASK) == LETTER_REST)
        {
            rest++;
        }
        records.push_back(NPalmDocPacker::Pack(QByteArrayView(text).sliced(pos, size)) + text.sliced(pos + size, rest) + static_cast<char>(rest));
    }
    return records;
}

void WriteBook(const QByteArray& name, const std::vector<QByteArray>& records, NFileWriter& out)
{
    constexpr qsizetype NAME_SIZE = 32;
    constexpr quint64 HEADER_SIZE = 78;
    constexpr quint64 RECORD_SIZE = 8;
    constexpr size_t MAX_RECORDS = 65535;
    if(records.size() > MAX_RECORDS)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    const quint32 now = static_cast<quint32>(QDateTime::currentSecsSinceEpoch());
    NByteBuilder header;
    header.AddBytes(name.left(NAME_SIZE - 1).leftJustified(NAME_SIZE, '\0'));
    header.AddBe(quint32{ 0 }); // flags and version
    header.AddBe(now);
    header.AddBe(now);
    for(int index = 0; index < 4; index++) // last backup, changes, and two tables
    {
        header.AddBe(quint32{ 0 });
    }
    header.AddBytes("BOOKMOBI");
    header.AddBe(static_cast<quint32>(records.size() * 2));
    header.AddBe(quint32{ 0 });
    header.AddBe(static_cast<quint16>(records.size()));
    quint64 pos = HEADER_SIZE + records.size() * RECORD_SIZE + sizeof(quint16);
    for(size_t index = 0; index < records.size(); index++)
    {
        header.AddBe(static_cast<quint32>(pos));
        header.AddBe(static_cast<quint32>(index * 2));
        pos += static_cast<quint64>(records[index].size());
    }
    header.AddBe(quint16{ 0 });
    if(pos > std::numeric_limits<quint32>::max())
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    out.Write(header.GetBytes());
    for(const QByteArray& record : records)
    {
        out.Write(record);
    }
}

}

QStringList NMobiWriter::GetSuffixes() const
{
    return { QStringLiteral("mobi") };
}

QList<NPackSlot> NMobiWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    NPackSlot info;
    info.key = INFO;
    info.kind = NSlotKind::ONE_FILE;
    info.patterns = QStringList{ QStringLiteral("info.txt") };
    NPackSlot text;
    text.key = TEXT;
    text.isRequired = true;
    text.patterns = QStringList{ QStringLiteral("*.html"), QStringLiteral("*.htm"), QStringLiteral("*.xhtml"), QStringLiteral("*.txt") };
    for(const QLatin1StringView& pattern : OTHERS)
    {
        text.patterns.push_back(QString(pattern));
    }
    NPackSlot pictures;
    pictures.key = PICTURES;
    pictures.patterns = QStringList{ QStringLiteral("*.jpg"), QStringLiteral("*.jpeg"), QStringLiteral("*.gif"), QStringLiteral("*.png"), QStringLiteral("*.bmp") };
    NPackSlot title;
    title.key = TITLE;
    title.kind = NSlotKind::ONE_TEXT;
    NPackSlot author;
    author.key = AUTHOR;
    author.kind = NSlotKind::ONE_TEXT;
    return { info, text, pictures, title, author };
}

bool NMobiWriter::IsFolderRoot([[maybe_unused]] const QString& suffix) const
{
    return true;
}

void NMobiWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    QString title = job.values.value(TITLE).trimmed();
    QString author = job.values.value(AUTHOR).trimmed();
    const NPackItem* const info = job.FindFile(INFO);
    if(info != nullptr)
    {
        // As we write it for a book
        constexpr quint64 MAX_INFO = 1024 * 1024;
        const QString lines = QString::fromUtf8(input.Read(*info, MAX_INFO)).remove(QChar(QChar::ByteOrderMark));
        for(const QString& line : lines.split(QLatin1Char('\n')))
        {
            const QString value = line.section(QLatin1Char(':'), 1).trimmed();
            title = title.isEmpty() && line.startsWith(QStringLiteral("Title:")) ? value : title;
            author = author.isEmpty() && line.startsWith(QStringLiteral("Author:")) ? value : author;
        }
    }
    const QList<NPackItem> pictures = job.GetFiles(PICTURES);
    NLayout layout;
    QStringList paths;
    for(const NPackItem& picture : pictures)
    {
        if(!layout.cover && QFileInfo(picture.path).completeBaseName().compare(QStringLiteral("cover"), Qt::CaseInsensitive) == 0)
        {
            layout.cover = static_cast<quint32>(paths.size());
        }
        paths.push_back(picture.path);
    }
    QList<NPackItem> texts = job.GetFiles(TEXT);
    texts.removeIf([](const NPackItem& item)
                   {
                       constexpr std::array SUFFIXES{ QLatin1StringView("html"), QLatin1StringView("htm"), QLatin1StringView("xhtml"), QLatin1StringView("txt") };
                       return std::ranges::find(SUFFIXES, QFileInfo(item.path).suffix().toLower()) == SUFFIXES.end();
                   });
    if(texts.isEmpty())
    {
        throw NArchiveError(NArchiveErrorKind::EMPTY_SLOT, Text(QStringLiteral("slot.text")));
    }
    const auto isOld = [](const NPackItem& item) // the same book again, as we unpack it
    {
        return item.path.startsWith(QStringLiteral("old/"));
    };
    const bool hasNew = !std::ranges::all_of(texts, isOld);
    NMobiPages pages(paths);
    for(const NPackItem& item : texts)
    {
        if(!hasNew || !isOld(item))
        {
            pages.Add(item.path, input.Read(item));
        }
    }
    title = !title.isEmpty() ? title : !pages.GetTitle().isEmpty() ? pages.GetTitle()
                                                                   : QFileInfo(texts.first().path).completeBaseName();

    const QByteArray text = pages.Finish();
    std::vector<QByteArray> records = PackText(text);
    layout.textSize = static_cast<quint32>(text.size());
    layout.textCount = static_cast<quint32>(records.size());
    layout.pictureStart = layout.textCount + 1;
    layout.pictureCount = static_cast<quint32>(pictures.size());
    for(const NPackItem& picture : pictures)
    {
        records.push_back(input.Read(picture));
    }
    NByteBuilder sizes;
    sizes.AddBe(layout.textSize);
    records.push_back(QByteArray::fromHex("464C4953000000080041000000000000FFFFFFFF000100030000000300000001FFFFFFFF"));
    records.push_back(QByteArray::fromHex("4643495300000014000000100000000100000000") + ToBytes(sizes) + QByteArray::fromHex("0000000000000020000000080001000100000000"));
    records.push_back(QByteArray::fromHex("E98E0D0A"));
    records.insert(records.begin(), MakeHeader(layout, title.toUtf8(), author.toUtf8()));
    QByteArray name = title.toLatin1().replace('?', '_').replace(' ', '_');
    WriteBook(name, records, out);
}

}
