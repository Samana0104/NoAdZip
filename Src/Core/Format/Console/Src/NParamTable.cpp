#include "NParamTable.h"

#include "NByteBuilder.h"
#include "NByteParser.h"
#include "NCsvReader.h"
#include "NPackField.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 HEADER_SIZE = 20;
constexpr quint32 ITEM_SIZE = 16;
constexpr size_t ALIGNMENT = 4;
constexpr QLatin1StringView TEXT_TYPE{ "text" };
constexpr QLatin1StringView BYTES_TYPE{ "bytes" };
constexpr QLatin1StringView NUMBER_TYPE{ "number" };
constexpr QLatin1StringView HEX_START{ "0x" };

[[nodiscard]] QString Quote(QString text)
{
    text.replace(QLatin1Char('"'), QStringLiteral("\"\""));
    return QLatin1Char('"') + text + QLatin1Char('"');
}

// Bytes that are no text are written in hexadecimal.
[[nodiscard]] QString ToText(const QByteArray& bytes)
{
    const QString text = QString::fromUtf8(bytes);
    const bool isText = text.toUtf8() == bytes && !text.startsWith(HEX_START) && std::ranges::none_of(text, [](QChar letter)
                                                                                                      {
                                                                                                          return letter.unicode() < u' ' && letter != u'\n' && letter != u'\t';
                                                                                                      });
    return isText ? text : HEX_START + QString::fromLatin1(bytes.toHex());
}

[[nodiscard]] quint32 GetSize(const NParamTable::NField& field)
{
    quint32 size = sizeof(quint32);
    if(field.kind != NParamTable::NKind::NUMBER)
    {
        size = static_cast<quint32>(field.text.size()) + (field.kind == NParamTable::NKind::TEXT ? 1 : 0);
    }
    return size;
}

}

NParamTable::NParamTable(const QByteArray& file)
{
    constexpr quint32 MAX_FIELDS = 10000;
    NByteParser header(file);
    header.Skip(static_cast<quint64>(MAGIC.size()) + sizeof(quint32));
    const quint32 keysStart = header.ReadLe32();
    const quint32 valuesStart = header.ReadLe32();
    const quint32 count = header.ReadLe32();
    if(count > MAX_FIELDS)
    {
        ThrowDamaged();
    }
    for(quint32 index = 0; index < count; index++)
    {
        const quint16 keyPos = header.ReadLe16();
        NField field;
        field.kind = static_cast<NKind>(header.ReadLe16());
        const quint32 size = header.ReadLe32();
        field.maxSize = header.ReadLe32();
        const quint32 valuePos = header.ReadLe32();
        NByteParser place(file);
        place.Seek(quint64{ keysStart } + keyPos);
        field.key = place.ReadCString();
        place.Seek(quint64{ valuesStart } + valuePos);
        switch(field.kind)
        {
        case NKind::NUMBER:
            field.number = place.ReadLe32();
            break;
        case NKind::TEXT:
            field.text = place.ReadBytes(size);
            field.text.truncate(field.text.indexOf('\0') < 0 ? field.text.size() : field.text.indexOf('\0'));
            break;
        case NKind::BYTES:
            field.text = place.ReadBytes(size);
            break;
        default:
            ThrowDamaged();
        }
        this->fields.push_back(field);
    }
}

NParamTable::NParamTable(QList<NField> fields)
    : fields(std::move(fields))
{
    std::ranges::sort(this->fields, {}, &NField::key);
}

QByteArray NParamTable::MakeFile() const
{
    constexpr quint32 VERSION = 0x101;
    NByteBuilder items;
    NByteBuilder keys;
    NByteBuilder values;
    for(const NField& field : this->fields)
    {
        const quint32 size = GetSize(field);
        const quint32 space = std::max(field.maxSize, (size + static_cast<quint32>(ALIGNMENT) - 1) / static_cast<quint32>(ALIGNMENT) * static_cast<quint32>(ALIGNMENT));
        items.AddLe(NPackField::Fit<quint16>(keys.GetBytes().size()));
        items.AddLe(static_cast<quint16>(field.kind));
        items.AddLe(size);
        items.AddLe(space);
        items.AddLe(static_cast<quint32>(values.GetBytes().size()));
        keys.AddBytes(field.key);
        keys.AddU8(0);
        if(field.kind == NKind::NUMBER)
        {
            values.AddLe(field.number);
            values.AddBytes(QByteArray(space - static_cast<qsizetype>(sizeof(quint32)), '\0'));
        }
        else
        {
            values.AddBytes(NPackField::Pad(field.text, space));
        }
        values.Pad(ALIGNMENT);
    }
    keys.Pad(ALIGNMENT);
    const quint32 keysStart = HEADER_SIZE + static_cast<quint32>(this->fields.size()) * ITEM_SIZE;
    NByteBuilder file;
    file.AddBytes(MAGIC.toByteArray());
    file.AddLe(VERSION);
    file.AddLe(keysStart);
    file.AddLe(keysStart + static_cast<quint32>(keys.GetBytes().size()));
    file.AddLe(static_cast<quint32>(this->fields.size()));
    file.AddBytes(items.GetBytes());
    file.AddBytes(keys.GetBytes());
    file.AddBytes(values.GetBytes());
    const std::vector<quint8>& bytes = file.GetBytes();
    return QByteArray(reinterpret_cast<const char*>(bytes.data()), static_cast<qsizetype>(bytes.size()));
}

QByteArray NParamTable::MakeCsv() const
{
    QString csv = QStringLiteral("\uFEFFkey,value,type,size\n");
    for(const NField& field : this->fields)
    {
        const bool isNumber = field.kind == NKind::NUMBER;
        const QLatin1StringView type = isNumber ? NUMBER_TYPE : field.kind == NKind::TEXT ? TEXT_TYPE
                                                                                          : BYTES_TYPE;
        const QString value = isNumber ? QString::number(field.number) : Quote(ToText(field.text));
        csv += Quote(QString::fromUtf8(field.key)) + QLatin1Char(',') + value + QLatin1Char(',') + type + QLatin1Char(',') + QString::number(field.maxSize) + QLatin1Char('\n');
    }
    return csv.toUtf8();
}

NParamTable NParamTable::FromCsv(const QByteArray& csv)
{
    constexpr quint32 MAX_SIZE = 1024 * 1024;
    enum NColumn
    {
        KEY,
        VALUE,
        TYPE,
        SIZE
    };
    QString text = QString::fromUtf8(csv);
    if(text.startsWith(QChar(QChar::ByteOrderMark)))
    {
        text.remove(0, 1);
    }
    QList<NField> fields;
    for(const QStringList& row : NCsvReader::Parse(text))
    {
        const QString key = row.value(KEY).trimmed();
        const QString value = row.value(VALUE);
        if(key.isEmpty() || (fields.isEmpty() && key == QLatin1StringView("key")))
        {
            continue;
        }
        NField field;
        field.key = key.toUtf8();
        const QString type = row.value(TYPE).trimmed();
        bool isNumber = false;
        field.number = value.trimmed().toUInt(&isNumber, 0);
        if(type == NUMBER_TYPE)
        {
            field.kind = NKind::NUMBER;
        }
        else if(type == BYTES_TYPE)
        {
            field.kind = NKind::BYTES;
        }
        const bool isHex = field.kind == NKind::BYTES && value.startsWith(HEX_START);
        field.text = isHex ? QByteArray::fromHex(value.sliced(HEX_START.size()).toLatin1()) : value.toUtf8();
        field.maxSize = row.value(SIZE).trimmed().toUInt();
        if((field.kind == NKind::NUMBER && !isNumber) || field.maxSize > MAX_SIZE || field.text.size() > MAX_SIZE)
        {
            ThrowUnsupported(key);
        }
        fields.push_back(field);
    }
    return NParamTable(std::move(fields));
}

}
