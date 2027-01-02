#include "NCriTableBuilder.h"

#include "NPackField.h"

namespace NoAdZip
{

namespace
{

constexpr QByteArrayView NO_TEXT{ "<NULL>" };

}

NCriTableBuilder::NCriTableBuilder(const QByteArray& name, std::span<const NColumn> columns)
{
    constexpr quint8 IS_IN_ROW = 0x40;
    static_cast<void>(FindText(NO_TEXT.toByteArray()));
    static_cast<void>(FindText(name)); // always the second text
    for(const NColumn& item : columns)
    {
        this->columnList.AddU8(static_cast<quint8>(item.field));
        this->columnList.AddBe(FindText(item.name));
        if(item.field == NField::ONE_TEXT)
        {
            this->columnList.AddBe(quint32{ 0 });
        }
        if((static_cast<quint8>(item.field) & IS_IN_ROW) != 0)
        {
            this->fields.push_back(item.field);
        }
        this->columnCount++;
    }
}

quint32 NCriTableBuilder::FindText(const QByteArray& text)
{
    const auto known = this->textPlaces.constFind(text);
    if(known != this->textPlaces.constEnd())
    {
        return *known;
    }
    const quint32 place = NPackField::Fit<quint32>(static_cast<quint64>(this->texts.size()));
    this->textPlaces.insert(text, place);
    this->texts += text + '\0';
    return place;
}

NCriTableBuilder::NField NCriTableBuilder::Next()
{
    const NField field = this->fields.at(this->column);
    this->rowCount += this->column == 0 ? 1 : 0;
    this->column = (this->column + 1) % this->fields.size();
    return field;
}

void NCriTableBuilder::AddNumber(quint64 value)
{
    switch(Next())
    {
    case NField::U16:
        this->rows.AddBe(NPackField::Fit<quint16>(value));
        break;
    case NField::U32:
        this->rows.AddBe(NPackField::Fit<quint32>(value));
        break;
    default:
        this->rows.AddBe(value);
        break;
    }
}

void NCriTableBuilder::AddText(const QByteArray& text)
{
    static_cast<void>(Next());
    this->rows.AddBe(FindText(text.isEmpty() ? NO_TEXT.toByteArray() : text));
}

void NCriTableBuilder::AddNoBytes()
{
    static_cast<void>(Next());
    this->rows.AddBe(quint64{ 0 });
}

std::vector<quint8> NCriTableBuilder::Build() const
{
    constexpr quint16 VERSION = 1;
    constexpr quint32 HEAD_SIZE = 24; // behind the mark and the size
    constexpr quint32 ALIGNMENT = 8;
    const quint64 rowsStart = HEAD_SIZE + this->columnList.GetBytes().size();
    const quint64 textsStart = rowsStart + this->rows.GetBytes().size();
    const quint64 end = (textsStart + static_cast<quint64>(this->texts.size()) + ALIGNMENT - 1) / ALIGNMENT * ALIGNMENT;
    NByteBuilder table;
    table.AddBytes(QByteArrayLiteral("@UTF"));
    table.AddBe(NPackField::Fit<quint32>(end));
    table.AddBe(VERSION);
    table.AddBe(NPackField::Fit<quint16>(rowsStart));
    table.AddBe(static_cast<quint32>(textsStart));
    table.AddBe(static_cast<quint32>(end));
    table.AddBe(static_cast<quint32>(NO_TEXT.size() + 1)); // the name of the table
    table.AddBe(this->columnCount);
    table.AddBe(NPackField::Fit<quint16>(this->rowCount == 0 ? 0 : this->rows.GetBytes().size() / this->rowCount));
    table.AddBe(this->rowCount);
    table.AddBytes(this->columnList.GetBytes());
    table.AddBytes(this->rows.GetBytes());
    table.AddBytes(this->texts);
    table.Pad(ALIGNMENT);
    return table.GetBytes();
}

}
