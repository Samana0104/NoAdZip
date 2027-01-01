#include "NMsiDatabase.h"

#include "NByteBuilder.h"
#include "NPackField.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 SHORT_NUMBER_WIDTH = 2;
constexpr quint32 LONG_NUMBER_WIDTH = 4;

[[nodiscard]] QByteArray ToBytes(const NByteBuilder& data)
{
    return QByteArray(reinterpret_cast<const char*>(data.GetBytes().data()), static_cast<qsizetype>(data.GetBytes().size()));
}

void AddNumber(NByteBuilder& out, quint32 value, quint32 width)
{
    for(quint32 index = 0; index < width; index++)
    {
        out.AddU8(static_cast<quint8>(value >> (8 * index)));
    }
}

}

QString NMsiDatabase::EncodeName(const QString& name, bool isTable)
{
    constexpr char16_t PAIR_START = 0x3800;
    constexpr char16_t SINGLE_START = 0x4800;
    constexpr char16_t TABLE_MARK = 0x4840;
    constexpr int LETTER_BITS = 6;
    const QString letters = QStringLiteral("0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz._");
    QString encoded = isTable ? QString(QChar(TABLE_MARK)) : QString();
    for(qsizetype position = 0; position < name.size(); position++)
    {
        const qsizetype first = letters.indexOf(name.at(position));
        const qsizetype second = position + 1 < name.size() ? letters.indexOf(name.at(position + 1)) : -1;
        if(first < 0)
        {
            encoded += name.at(position);
        }
        else if(second < 0)
        {
            encoded += QChar(static_cast<char16_t>(SINGLE_START + first));
        }
        else
        {
            encoded += QChar(static_cast<char16_t>(PAIR_START + first + (second << LETTER_BITS)));
            position++;
        }
    }
    return encoded;
}

quint32 NMsiDatabase::AddText(const QString& text)
{
    quint32 number = 0; // for no text
    if(!text.isEmpty())
    {
        const auto found = this->numbers.constFind(text);
        if(found != this->numbers.constEnd())
        {
            number = *found;
        }
        else
        {
            this->texts.push_back(text.toUtf8());
            this->useCounts.push_back(0);
            number = static_cast<quint32>(this->texts.size());
            this->numbers.insert(text, number);
        }
        this->useCounts[number - 1]++;
    }
    return number;
}

int NMsiDatabase::GetType(const NColumn& column)
{
    constexpr int VALID = 0x0100;
    constexpr int LOCAL = 0x0200;
    constexpr int SHORT_NUMBER = 0x0400; // also for texts
    constexpr int TEXT = 0x0800;
    constexpr int CAN_BE_EMPTY = 0x1000;
    constexpr int KEY = 0x2000;
    int type = VALID | (column.isKey ? KEY : 0) | (column.canBeEmpty ? CAN_BE_EMPTY : 0);
    switch(column.kind)
    {
    case NKind::TEXT:
        type |= TEXT | SHORT_NUMBER | column.size;
        break;
    case NKind::LOCAL_TEXT:
        type |= TEXT | SHORT_NUMBER | LOCAL | column.size;
        break;
    case NKind::SHORT:
        type |= SHORT_NUMBER | static_cast<int>(SHORT_NUMBER_WIDTH);
        break;
    case NKind::LONG:
        type |= static_cast<int>(LONG_NUMBER_WIDTH);
        break;
    }
    return type;
}

void NMsiDatabase::AddTable(const QString& name, const std::vector<NColumn>& columns, const std::vector<NRow>& rows)
{
    constexpr quint32 SHORT_BIAS = 0x8000; // so that 0 can mean "no value"
    constexpr quint32 LONG_BIAS = 0x80000000;
    NTable& table = this->tables[name];
    table.columns = columns;
    for(const NRow& row : rows)
    {
        std::vector<quint32> stored;
        for(size_t index = 0; index < columns.size(); index++)
        {
            const QString* const text = std::get_if<QString>(&row[index]);
            quint32 value = 0;
            if(text)
            {
                value = AddText(*text);
            }
            else if(const std::optional<int> number = std::get<std::optional<int>>(row[index]))
            {
                value = static_cast<quint32>(*number) + (columns[index].kind == NKind::SHORT ? SHORT_BIAS : LONG_BIAS);
            }
            stored.push_back(value);
        }
        table.rows.push_back(std::move(stored));
    }
}

std::vector<quint32> NMsiDatabase::GetWidths(const NTable& table, quint32 textWidth)
{
    std::vector<quint32> widths;
    for(const NColumn& column : table.columns)
    {
        const quint32 numberWidth = column.kind == NKind::SHORT ? SHORT_NUMBER_WIDTH : LONG_NUMBER_WIDTH;
        const bool isText = column.kind == NKind::TEXT || column.kind == NKind::LOCAL_TEXT;
        widths.push_back(isText ? textWidth : numberWidth);
    }
    return widths;
}

QList<NPackItem> NMsiDatabase::MakeStreams()
{
    constexpr quint16 CODE_PAGE_UTF8 = 65001;
    constexpr quint16 LONG_NUMBERS = 0x8000;
    constexpr quint32 LONG_TEXT_WIDTH = 3;
    constexpr int NAME_SIZE = 64;
    // Two tables describe the others.
    std::vector<NRow> tableRows;
    std::vector<NRow> columnRows;
    for(const auto& [name, table] : this->tables)
    {
        tableRows.push_back({ name });
        for(size_t index = 0; index < table.columns.size(); index++)
        {
            columnRows.push_back({ name, static_cast<int>(index + 1), table.columns[index].name, GetType(table.columns[index]) });
        }
    }
    AddTable(QStringLiteral("_Tables"), { { QStringLiteral("Name"), NKind::TEXT, NAME_SIZE, true } }, tableRows);
    AddTable(QStringLiteral("_Columns"), { { QStringLiteral("Table"), NKind::TEXT, NAME_SIZE, true }, { QStringLiteral("Number"), NKind::SHORT, 0, true }, { QStringLiteral("Name"), NKind::TEXT, NAME_SIZE }, { QStringLiteral("Type"), NKind::SHORT } }, columnRows);

    const bool isLong = this->texts.size() > std::numeric_limits<quint16>::max();
    const quint32 textWidth = isLong ? LONG_TEXT_WIDTH : SHORT_NUMBER_WIDTH;
    QList<NPackItem> streams;
    for(auto& [name, table] : this->tables)
    {
        // The rows are sorted by their keys as they are stored, and all values of a column come together.
        std::ranges::sort(table.rows);
        const std::vector<quint32> widths = GetWidths(table, textWidth);
        NByteBuilder data;
        for(size_t column = 0; column < widths.size(); column++)
        {
            for(const std::vector<quint32>& row : table.rows)
            {
                AddNumber(data, row[column], widths[column]);
            }
        }
        streams.push_back(NPackItem::Make(EncodeName(name, true), ToBytes(data)));
    }
    NByteBuilder pool;
    QByteArray allTexts;
    pool.AddLe(CODE_PAGE_UTF8);
    pool.AddLe(isLong ? LONG_NUMBERS : quint16{ 0 });
    for(size_t index = 0; index < this->texts.size(); index++)
    {
        pool.AddLe(NPackField::Fit<quint16>(static_cast<quint64>(this->texts[index].size())));
        pool.AddLe(static_cast<quint16>(std::min<quint32>(this->useCounts[index], std::numeric_limits<quint16>::max())));
        allTexts += this->texts[index];
    }
    streams.push_back(NPackItem::Make(EncodeName(QStringLiteral("_StringPool"), true), ToBytes(pool)));
    streams.push_back(NPackItem::Make(EncodeName(QStringLiteral("_StringData"), true), allTexts));
    return streams;
}

}
