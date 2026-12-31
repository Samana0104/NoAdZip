#include "NExcelWorkbook.h"

#include <QDateTime>
#include <QLocale>
#include <QTimeZone>
#include <QtEndian>

#include "NByteParser.h"
#include "NDocumentFiles.h"
#include "NGamePack.h"
#include "NNameDecoder.h"
#include "NOfficeArt.h"
#include "NOfficeCipher.h"
#include "NProgramFile.h"

namespace NoAdZip
{

namespace
{

enum class NRecordKind : quint16
{
    FORMULA = 0x06,
    END = 0x0A,
    DATE_SYSTEM = 0x22,
    FILE_PASS = 0x2F,
    CONTINUE = 0x3C,
    CODE_PAGE = 0x42,
    SHEET = 0x85,
    MANY_NUMBERS = 0xBD,
    RICH_TEXT = 0xD6,
    CELL_STYLE = 0xE0,
    INTERFACE = 0xE1,
    DRAWINGS = 0xEB,
    TEXTS = 0xFC,
    SHARED_TEXT = 0xFD,
    REVISION_HEAD = 0x138,
    EXCLUSIVE = 0x194,
    FILE_LOCK = 0x195,
    REVISION_INFO = 0x196,
    NUMBER = 0x203,
    TEXT = 0x204,
    TRUTH_OR_ERROR = 0x205,
    FORMULA_TEXT = 0x207,
    SHORT_NUMBER = 0x27E,
    FORMAT = 0x41E,
    START = 0x809
};

constexpr quint64 RECORD_HEADER_SIZE = 4;

// A record together with the ones that continue it
struct NRecord
{
    NRecordKind kind = NRecordKind::END;
    std::vector<QByteArray> parts;
};

// Reads the content of a record. Numbers never cross the border of two parts, but texts can.
class NRecordReader final
{
public:
    explicit NRecordReader(const NRecord& record)
        : record(record)
    {
    }

    template <typename TNumber>
    [[nodiscard]] TNumber Read()
    {
        const TNumber value = qFromLittleEndian<TNumber>(Take(sizeof(TNumber)).constData());
        return value;
    }

    [[nodiscard]] QByteArray Take(qsizetype size)
    {
        if(size == 0)
        {
            return {};
        }
        while(this->part < this->record.parts.size() && this->position == this->record.parts[this->part].size())
        {
            this->part++;
            this->position = 0;
        }
        if(this->part >= this->record.parts.size() || size > this->record.parts[this->part].size() - this->position)
        {
            ThrowDamaged();
        }
        const QByteArray bytes = this->record.parts[this->part].sliced(this->position, size);
        this->position += size;
        return bytes;
    }

    void Skip(quint64 size)
    {
        while(size > 0)
        {
            const qsizetype count = static_cast<qsizetype>(std::min(size, static_cast<quint64>(GetLeftInPart())));
            if(count == 0)
            {
                ThrowDamaged();
            }
            static_cast<void>(Take(count));
            size -= static_cast<quint64>(count);
        }
    }

    // A text with one or two bytes for each letter. After a border there is a new byte that tells which.
    [[nodiscard]] QString ReadLetters(quint32 count, bool isWide)
    {
        QString text;
        quint32 left = count;
        while(left > 0 && !IsAtEnd()) // Some programs write a size that is too large.
        {
            if(this->part < this->record.parts.size() && this->position == this->record.parts[this->part].size())
            {
                isWide = (Read<quint8>() & IS_WIDE) != 0;
            }
            const quint32 size = isWide ? 2 : 1;
            const quint32 available = std::min(left, static_cast<quint32>(GetLeftInPart()) / size);
            if(available == 0)
            {
                ThrowDamaged();
            }
            const QByteArray bytes = Take(static_cast<qsizetype>(available * size));
            text += isWide ? NNameDecoder::DecodeUtf16(bytes) : QString::fromLatin1(bytes);
            left -= available;
        }
        return text;
    }

    // The texts of Excel 97 and later. count: of letters
    [[nodiscard]] QString ReadText(quint32 count)
    {
        constexpr quint8 HAS_EXTENSION = 4;
        constexpr quint8 HAS_STYLES = 8;
        constexpr quint64 STYLE_SIZE = 4;
        const quint8 flags = Read<quint8>();
        const quint64 styles = (flags & HAS_STYLES) ? Read<quint16>() : 0;
        const quint64 extension = (flags & HAS_EXTENSION) ? Read<quint32>() : 0;
        const QString text = ReadLetters(count, (flags & IS_WIDE) != 0);
        Skip(styles * STYLE_SIZE + extension);
        return text;
    }

    [[nodiscard]] bool IsAtEnd() const
    {
        const bool isAtEnd = this->part + 1 >= this->record.parts.size() && GetLeftInPart() == 0;
        return isAtEnd;
    }

private:
    static constexpr quint8 IS_WIDE = 1;

    [[nodiscard]] qsizetype GetLeftInPart() const
    {
        size_t index = this->part;
        qsizetype start = this->position;
        while(index < this->record.parts.size() && start == this->record.parts[index].size())
        {
            index++;
            start = 0;
        }
        const qsizetype left = index < this->record.parts.size() ? this->record.parts[index].size() - start : 0;
        return left;
    }

    const NRecord& record;
    size_t part = 0;
    qsizetype position = 0;
};

enum class NNumberStyle : quint8
{
    PLAIN = 0,
    DATE = 1,
    TIME = 2,
    DATE_AND_TIME = 3
};

struct NSheet
{
    QString name;
    quint32 offset = 0;
};

// What all sheets share
struct NBook
{
    QByteArray data;
    bool isOld = false; // before Excel 97
    bool startsIn1904 = false;
    unsigned codePage = NNameDecoder::WESTERN;
    std::vector<NSheet> sheets;
    std::vector<QString> texts;
    std::map<quint16, NNumberStyle> formats;
    std::vector<quint16> cellFormats; // by the number of the cell style
};

// The time that a format shows. It is the letters outside of quotes and brackets that count.
[[nodiscard]] NNumberStyle FindStyle(const QString& format)
{
    bool hasDate = false;
    bool hasTime = false;
    bool hasMonth = false;
    bool isQuoted = false;
    for(qsizetype index = 0; index < format.size(); index++)
    {
        const QChar letter = format[index].toLower();
        if(letter == QLatin1Char('"'))
        {
            isQuoted = !isQuoted;
        }
        else if(isQuoted)
        {
            continue;
        }
        else if(letter == QLatin1Char('\\') || letter == QLatin1Char('_') || letter == QLatin1Char('*'))
        {
            index++;
        }
        else if(letter == QLatin1Char('['))
        {
            const qsizetype end = format.indexOf(QLatin1Char(']'), index);
            const QString inside = format.mid(index + 1, end - index - 1).toLower();
            const bool isElapsed = !inside.isEmpty() && (inside.count(QLatin1Char('h')) == inside.size() || inside.count(QLatin1Char('m')) == inside.size() || inside.count(QLatin1Char('s')) == inside.size());
            hasTime = hasTime || isElapsed;
            index = end < 0 ? format.size() : end;
        }
        else if(letter == QLatin1Char(';'))
        {
            break; // The rest is for negative numbers and texts.
        }
        else
        {
            hasDate = hasDate || letter == QLatin1Char('y') || letter == QLatin1Char('d');
            hasTime = hasTime || letter == QLatin1Char('h') || letter == QLatin1Char('s');
            hasMonth = hasMonth || letter == QLatin1Char('m');
        }
    }
    hasDate = hasDate || (hasMonth && !hasTime);
    const NNumberStyle style = static_cast<NNumberStyle>((hasDate ? 1 : 0) | (hasTime ? 2 : 0));
    return style;
}

[[nodiscard]] NNumberStyle GetBuiltInStyle(quint16 format)
{
    struct NRange
    {
        quint16 first;
        quint16 last;
        NNumberStyle style;
    };
    static constexpr std::array RANGES{ NRange{ 14, 17, NNumberStyle::DATE }, NRange{ 18, 21, NNumberStyle::TIME }, NRange{ 22, 22, NNumberStyle::DATE_AND_TIME }, NRange{ 27, 31, NNumberStyle::DATE }, NRange{ 32, 35, NNumberStyle::TIME }, NRange{ 36, 36, NNumberStyle::DATE }, NRange{ 45, 47, NNumberStyle::TIME }, NRange{ 50, 58, NNumberStyle::DATE } };
    const auto range = std::ranges::find_if(RANGES, [format](const NRange& candidate)
                                            {
                                                return format >= candidate.first && format <= candidate.last;
                                            });
    const NNumberStyle style = range == RANGES.end() ? NNumberStyle::PLAIN : range->style;
    return style;
}

[[nodiscard]] QByteArray MakeNumber(const NBook& book, double number, quint16 cellStyle)
{
    constexpr double MAX_DAY = 2958466; // the year 10000
    constexpr double SECONDS_PER_DAY = 86400;
    constexpr double FIRST_RIGHT_DAY = 60; // Excel believes that 1900 was a leap year.
    const quint16 format = cellStyle < book.cellFormats.size() ? book.cellFormats[cellStyle] : quint16{ 0 };
    const auto known = book.formats.find(format);
    NNumberStyle style = known == book.formats.end() ? GetBuiltInStyle(format) : known->second;
    if(!(number >= 0 && number < MAX_DAY))
    {
        style = NNumberStyle::PLAIN;
    }
    if(style == NNumberStyle::PLAIN)
    {
        const QByteArray text = QByteArray::number(number, 'g', QLocale::FloatingPointShortest);
        return text;
    }
    const qint64 seconds = std::llround(number * SECONDS_PER_DAY);
    if(style == NNumberStyle::TIME)
    {
        // Can be more than a day
        const QString time = QStringLiteral("%1:%2:%3").arg(seconds / 3600, 2, 10, QLatin1Char('0')).arg(seconds / 60 % 60, 2, 10, QLatin1Char('0')).arg(seconds % 60, 2, 10, QLatin1Char('0'));
        return time.toLatin1();
    }
    const QDate firstDay = book.startsIn1904 ? QDate(1904, 1, 1) : QDate(1899, 12, number < FIRST_RIGHT_DAY ? 31 : 30);
    const QDateTime date(firstDay, QTime(0, 0), QTimeZone::UTC);
    const QString text = date.addSecs(seconds).toString(style == NNumberStyle::DATE ? QStringLiteral("yyyy-MM-dd") : QStringLiteral("yyyy-MM-dd HH:mm:ss"));
    return text.toLatin1();
}

[[nodiscard]] double UnpackShortNumber(quint32 packed)
{
    constexpr quint32 IS_HUNDREDTH = 1;
    constexpr quint32 IS_INTEGER = 2;
    const double value = (packed & IS_INTEGER) ? static_cast<double>(static_cast<qint32>(packed) >> 2) : std::bit_cast<double>(static_cast<quint64>(packed & ~3U) << 32);
    const double number = (packed & IS_HUNDREDTH) ? value / 100 : value;
    return number;
}

[[nodiscard]] QByteArray GetErrorName(quint8 code)
{
    struct NName
    {
        quint8 code;
        const char* name;
    };
    static constexpr std::array NAMES{ NName{ 0, "#NULL!" }, NName{ 7, "#DIV/0!" }, NName{ 15, "#VALUE!" }, NName{ 23, "#REF!" }, NName{ 29, "#NAME?" }, NName{ 36, "#NUM!" }, NName{ 42, "#N/A" } };
    const auto found = std::ranges::find(NAMES, code, &NName::code);
    const QByteArray name = found == NAMES.end() ? QByteArrayLiteral("#ERROR") : QByteArray(found->name);
    return name;
}

[[nodiscard]] quint16 ReadWord(const QByteArray& data, quint64 offset)
{
    const quint8 low = static_cast<quint8>(data.at(static_cast<qsizetype>(offset)));
    const quint8 high = static_cast<quint8>(data.at(static_cast<qsizetype>(offset) + 1));
    return static_cast<quint16>(high << 8 | low);
}

// Goes through the records from a position on.
class NRecordList final
{
public:
    NRecordList(const QByteArray& data, quint64 offset)
        : data(data)
        , offset(offset)
    {
    }

    // Returns false at the end of the data.
    [[nodiscard]] bool Next(NRecord& record)
    {
        record.parts.clear();
        if(!HasHeader())
        {
            return false;
        }
        record.kind = GetKind();
        do
        {
            const quint64 size = ReadWord(this->data, this->offset + sizeof(quint16));
            const quint64 start = this->offset + RECORD_HEADER_SIZE;
            const quint64 count = std::min(size, static_cast<quint64>(this->data.size()) - start);
            record.parts.push_back(this->data.sliced(static_cast<qsizetype>(start), static_cast<qsizetype>(count)));
            this->offset = start + count;
        } while(HasHeader() && GetKind() == NRecordKind::CONTINUE);
        return true;
    }

private:
    [[nodiscard]] bool HasHeader() const
    {
        return this->offset + RECORD_HEADER_SIZE <= static_cast<quint64>(this->data.size());
    }

    [[nodiscard]] NRecordKind GetKind() const
    {
        const NRecordKind kind = static_cast<NRecordKind>(ReadWord(this->data, this->offset));
        return kind;
    }

    const QByteArray& data;
    quint64 offset;
};

// The headers of the records are not encrypted, but they count for the place in the key stream.
void Decrypt(QByteArray& data, const NOfficeRecordCipher& cipher, quint64 firstRecord)
{
    constexpr quint64 BLOCK_SIZE = 1024;
    constexpr quint64 SHEET_PLACE_SIZE = 4;
    static constexpr std::array PLAIN_KINDS{ NRecordKind::START, NRecordKind::FILE_PASS, NRecordKind::EXCLUSIVE, NRecordKind::FILE_LOCK, NRecordKind::INTERFACE, NRecordKind::REVISION_INFO, NRecordKind::REVISION_HEAD };
    QByteArray decrypted = data;
    cipher.Decrypt(decrypted, BLOCK_SIZE);
    quint64 offset = firstRecord;
    while(offset + RECORD_HEADER_SIZE <= static_cast<quint64>(data.size()))
    {
        const NRecordKind kind = static_cast<NRecordKind>(ReadWord(data, offset));
        const quint64 size = ReadWord(data, offset + sizeof(quint16));
        const quint64 start = offset + RECORD_HEADER_SIZE;
        const quint64 end = std::min(start + size, static_cast<quint64>(data.size()));
        const quint64 first = kind == NRecordKind::SHEET ? std::min(start + SHEET_PLACE_SIZE, end) : start;
        if(std::ranges::find(PLAIN_KINDS, kind) == PLAIN_KINDS.end())
        {
            std::memcpy(data.data() + first, decrypted.constData() + first, end - first);
        }
        offset = end;
    }
}

[[nodiscard]] QString ReadOldText(const NBook& book, NRecordReader& reader, quint32 count)
{
    const QString text = NDocumentFiles::DecodePage(reader.Take(static_cast<qsizetype>(count)), book.codePage);
    return text;
}

// Texts in cells have their size in front.
[[nodiscard]] QString ReadCellText(const NBook& book, NRecordReader& reader)
{
    const quint16 count = reader.Read<quint16>();
    QString text;
    if(count > 0)
    {
        text = book.isOld ? ReadOldText(book, reader, count) : reader.ReadText(count);
    }
    return text;
}

void ReadSheet(NBook& book, NRecordReader& reader)
{
    constexpr quint8 WORKSHEET = 0;
    constexpr quint8 MACRO_SHEET = 1;
    NSheet sheet;
    sheet.offset = reader.Read<quint32>();
    static_cast<void>(reader.Read<quint8>()); // whether it is hidden
    const quint8 kind = reader.Read<quint8>();
    const quint8 count = reader.Read<quint8>();
    sheet.name = book.isOld ? ReadOldText(book, reader, count) : reader.ReadText(count);
    if(kind == WORKSHEET || kind == MACRO_SHEET)
    {
        book.sheets.push_back(sheet);
    }
}

void ReadTexts(NBook& book, NRecordReader& reader)
{
    static_cast<void>(reader.Read<quint32>()); // how often they are used
    const quint32 count = reader.Read<quint32>();
    for(quint32 index = 0; index < count && !reader.IsAtEnd(); index++)
    {
        const quint16 size = reader.Read<quint16>();
        book.texts.push_back(reader.ReadText(size));
    }
}

// The first part of the stream is about the whole workbook. Returns the drawings.
[[nodiscard]] QByteArray ReadBook(NBook& book, const NFileReaderPtr& stream)
{
    constexpr quint16 FIRST_NEW_VERSION = 0x600;
    constexpr quint16 UTF16_PAGE = 1200;
    constexpr qsizetype NEW_START_SIZE = 16;
    QByteArray drawings;
    NRecordList records(book.data, 0);
    NRecord record;
    quint64 position = 0;
    bool isFirst = true;
    while(records.Next(record) && record.kind != NRecordKind::END)
    {
        NRecordReader reader(record);
        if(isFirst && record.kind != NRecordKind::START)
        {
            ThrowDamaged();
        }
        isFirst = false;
        switch(record.kind)
        {
        case NRecordKind::START:
            // Some programs write the old version, but the new records.
            book.isOld = reader.Read<quint16>() < FIRST_NEW_VERSION && record.parts.front().size() < NEW_START_SIZE;
            break;
        case NRecordKind::FILE_PASS:
            if(book.isOld || reader.Read<quint16>() == 0)
            {
                ThrowUnsupported(QStringLiteral("Office encryption"));
            }
            Decrypt(book.data, NOfficeRecordCipher(record.parts.front().sliced(sizeof(quint16)), *stream), position);
            break;
        case NRecordKind::DATE_SYSTEM:
            book.startsIn1904 = reader.Read<quint16>() != 0;
            break;
        case NRecordKind::CODE_PAGE:
        {
            const quint16 page = reader.Read<quint16>();
            book.codePage = page == UTF16_PAGE ? NNameDecoder::WESTERN : page;
            break;
        }
        case NRecordKind::SHEET:
            ReadSheet(book, reader);
            break;
        case NRecordKind::FORMAT:
        {
            const quint16 number = reader.Read<quint16>();
            QString format;
            if(book.isOld)
            {
                const quint8 count = reader.Read<quint8>();
                format = ReadOldText(book, reader, count);
            }
            else
            {
                format = ReadCellText(book, reader);
            }
            book.formats[number] = FindStyle(format);
            break;
        }
        case NRecordKind::CELL_STYLE:
            reader.Skip(sizeof(quint16));
            book.cellFormats.push_back(reader.Read<quint16>());
            break;
        case NRecordKind::TEXTS:
            ReadTexts(book, reader);
            break;
        case NRecordKind::DRAWINGS:
            for(const QByteArray& part : record.parts)
            {
                drawings += part;
            }
            break;
        default:
            break;
        }
        position += RECORD_HEADER_SIZE * record.parts.size();
        for(const QByteArray& part : record.parts)
        {
            position += static_cast<quint64>(part.size());
        }
    }
    return drawings;
}

using NCells = std::map<std::pair<quint16, quint16>, QByteArray>; // by row and column

void ReadCell(const NBook& book, const NRecord& record, NCells& cells, std::pair<quint16, quint16>& lastFormula)
{
    constexpr quint64 SHORT_NUMBER_SIZE = 6; // with its style
    constexpr quint16 IS_NOT_NUMBER = 0xFFFF;
    enum class NResult : quint8
    {
        TEXT = 0,
        TRUTH = 1,
        ERROR_CODE = 2
    };
    const auto getTruth = [](quint8 value)
    {
        return value != 0 ? QByteArrayLiteral("TRUE") : QByteArrayLiteral("FALSE");
    };
    NRecordReader reader(record);
    if(record.kind == NRecordKind::FORMULA_TEXT)
    {
        cells[lastFormula] = ReadCellText(book, reader).toUtf8();
        return;
    }
    const quint16 row = reader.Read<quint16>();
    quint16 column = reader.Read<quint16>();
    if(record.kind == NRecordKind::MANY_NUMBERS)
    {
        const quint64 count = static_cast<quint64>(record.parts.front().size()) / SHORT_NUMBER_SIZE;
        for(quint64 index = 0; index < count; index++)
        {
            const quint16 style = reader.Read<quint16>();
            if(reader.IsAtEnd())
            {
                break; // That was the number of the last column.
            }
            cells[{ row, column }] = MakeNumber(book, UnpackShortNumber(reader.Read<quint32>()), style);
            column++;
        }
        return;
    }
    const quint16 style = reader.Read<quint16>();
    QByteArray cell;
    switch(record.kind)
    {
    case NRecordKind::NUMBER:
        cell = MakeNumber(book, std::bit_cast<double>(reader.Read<quint64>()), style);
        break;
    case NRecordKind::SHORT_NUMBER:
        cell = MakeNumber(book, UnpackShortNumber(reader.Read<quint32>()), style);
        break;
    case NRecordKind::TEXT:
    case NRecordKind::RICH_TEXT:
        cell = ReadCellText(book, reader).toUtf8();
        break;
    case NRecordKind::SHARED_TEXT:
    {
        const quint32 text = reader.Read<quint32>();
        cell = text < book.texts.size() ? book.texts[text].toUtf8() : QByteArray();
        break;
    }
    case NRecordKind::TRUTH_OR_ERROR:
    {
        const quint8 value = reader.Read<quint8>();
        const bool isError = reader.Read<quint8>() != 0;
        cell = isError ? GetErrorName(value) : getTruth(value);
        break;
    }
    case NRecordKind::FORMULA:
    {
        const quint64 result = reader.Read<quint64>();
        const NResult kind = static_cast<NResult>(result & 0xFF);
        const quint8 value = static_cast<quint8>(result >> 16);
        lastFormula = { row, column };
        if(result >> 48 != IS_NOT_NUMBER)
        {
            cell = MakeNumber(book, std::bit_cast<double>(result), style);
        }
        else if(kind == NResult::TRUTH)
        {
            cell = getTruth(value);
        }
        else if(kind == NResult::ERROR_CODE)
        {
            cell = GetErrorName(value);
        }
        break;
    }
    default:
        return;
    }
    cells[{ row, column }] = cell;
}

[[nodiscard]] QByteArray MakeTable(const NBook& book, const NSheet& sheet)
{
    static constexpr std::array CELL_KINDS{ NRecordKind::NUMBER, NRecordKind::SHORT_NUMBER, NRecordKind::MANY_NUMBERS, NRecordKind::TEXT, NRecordKind::RICH_TEXT, NRecordKind::SHARED_TEXT, NRecordKind::TRUTH_OR_ERROR, NRecordKind::FORMULA, NRecordKind::FORMULA_TEXT };
    NCells cells;
    std::pair<quint16, quint16> lastFormula;
    NRecordList records(book.data, sheet.offset);
    NRecord record;
    int depth = 0; // Charts are inside of the sheet, with a start and an end of their own.
    while(records.Next(record))
    {
        if(record.kind == NRecordKind::START)
        {
            depth++;
        }
        else if(record.kind == NRecordKind::END)
        {
            depth--;
            if(depth <= 0)
            {
                break;
            }
        }
        else if(depth == 1 && std::ranges::find(CELL_KINDS, record.kind) != CELL_KINDS.end())
        {
            ReadCell(book, record, cells, lastFormula);
        }
    }

    QByteArray table = QByteArrayLiteral("\xEF\xBB\xBF"); // Without this mark, Excel reads the file in the code page of the system.
    quint16 row = 0;
    quint16 column = 0;
    for(const auto& [place, cell] : cells)
    {
        if(place.first > row)
        {
            table += QByteArrayLiteral("\r\n").repeated(place.first - row);
            row = place.first;
            column = 0;
        }
        table += QByteArray(place.second - column, ',');
        column = place.second;
        table += cell.isEmpty() ? QByteArray() : NDocumentFiles::QuoteCell(cell);
    }
    table += cells.empty() ? "" : "\r\n";
    return table;
}

}

void NExcelWorkbook::AddFiles(NPackedReader& reader, const NFileReaderPtr& stream, const QString& folder)
{
    const auto book = std::make_shared<NBook>();
    book->data = NDocumentFiles::Read(*stream);
    const QByteArray drawings = ReadBook(*book, stream);
    for(const NSheet& sheet : book->sheets)
    {
        NGamePack::AddMade(reader, folder + QStringLiteral("sheets/") + NProgramFile::CleanName(sheet.name) + QStringLiteral(".csv"), NArchiveEntry::UNKNOWN_SIZE, [book, sheet]
                           {
                               const QByteArray table = MakeTable(*book, sheet);
                               return table;
                           });
    }
    int number = 0;
    NOfficeArt::AddPictures(reader, NDocumentFiles::Wrap(stream, drawings), folder + QStringLiteral("images/"), number);
}

}
