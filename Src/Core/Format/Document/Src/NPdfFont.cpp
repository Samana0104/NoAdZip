#include "NPdfFont.h"

#include <QtEndian>

#include "NArchiveError.h"
#include "NByteParser.h"
#include "NNameDecoder.h"
#include "NPdfLetters.h"
#include "NPdfParser.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 MAX_ITEMS = 1 << 20; // in one table
constexpr unsigned BYTE_BITS = 8;
constexpr double EM = 1000;

using NTable = NPdfLetters::NTable;

[[nodiscard]] quint32 ToNumber(const QByteArray& bytes)
{
    quint32 number = 0;
    for(const char byte : bytes)
    {
        number = number << BYTE_BITS | static_cast<quint8>(byte);
    }
    return number;
}

[[nodiscard]] QString ToText(const QByteArray& bytes)
{
    QString text;
    for(qsizetype pos = 0; pos + 1 < bytes.size(); pos += 2)
    {
        text += QChar(qFromBigEndian<quint16>(bytes.constData() + pos));
    }
    if(bytes.size() == 1)
    {
        text = QString::fromLatin1(bytes);
    }
    return text;
}

// Names such as "g65" that only repeat a code
[[nodiscard]] QString FindByNumber(const QByteArray& name)
{
    constexpr uint FIRST_LETTER = ' ';
    qsizetype start = 0;
    while(start < name.size() && (name[start] < '0' || name[start] > '9'))
    {
        start++;
    }
    bool isNumber = false;
    const uint code = name.sliced(start).toUInt(&isNumber);
    return isNumber && code >= FIRST_LETTER && code <= std::numeric_limits<quint16>::max() ? QString(QChar(static_cast<char16_t>(code))) : QString();
}

}

NPdfFont::NPdfFont(const NPdfFile& file, const NPdfValue& font)
{
    if(font.Get("Subtype").IsName("Type0"))
    {
        LoadLarge(file, font);
    }
    else
    {
        LoadSimple(file, font);
    }
    const NPdfObject map = file.Follow(font.Get("ToUnicode"));
    if(map.HasStream())
    {
        LoadMap(file.UnpackAll(map), false);
    }
}

void NPdfFont::LoadSimple(const NPdfFile& file, const NPdfValue& font)
{
    constexpr double TYPEWRITER_WIDTH = 600;
    const QByteArray name = file.Get(font, "BaseFont").GetBytes();
    const NPdfValue encoding = file.Get(font, "Encoding");
    const NPdfValue base = encoding.GetKind() == NPdfKind::NAME ? encoding : file.Get(encoding, "BaseEncoding");
    const NPdfValue descriptor = file.Get(font, "FontDescriptor");
    NTable table = font.Get("Subtype").IsName("TrueType") ? NTable::WINDOWS : NTable::STANDARD;
    if(base.IsName("WinAnsiEncoding"))
    {
        table = NTable::WINDOWS;
    }
    else if(base.IsName("MacRomanEncoding"))
    {
        table = NTable::MAC;
    }
    else if(name.contains("Symbol") && base.GetKind() == NPdfKind::NOTHING)
    {
        table = NTable::SYMBOLS;
    }
    else if(name.contains("Dingbats"))
    {
        table = NTable::DINGBATS;
    }
    const std::span<const quint16> codes = NPdfLetters::GetTable(table);
    for(size_t code = 0; code < std::min(codes.size(), this->simpleLetters.size()); code++)
    {
        this->simpleLetters[code] = codes[code] != 0 ? QString(QChar(codes[code])) : QString();
    }
    const NPdfObject program = file.Follow(descriptor.Get("FontFile"));
    if(program.HasStream() && base.GetKind() == NPdfKind::NOTHING)
    {
        LoadOwnNames(file.UnpackAll(program));
    }
    size_t code = 0;
    const NPdfValue differences = file.Get(encoding, "Differences");
    for(const NPdfValue& item : differences.GetItems())
    {
        const NPdfValue value = file.Resolve(item);
        if(value.GetKind() == NPdfKind::NUMBER)
        {
            code = static_cast<size_t>(std::max<qint64>(value.GetInteger(), 0));
        }
        else if(code < this->simpleLetters.size())
        {
            const QString letter = NPdfLetters::Find(value.GetBytes());
            this->simpleLetters[code] = letter.isEmpty() && font.Get("Subtype").IsName("Type3") ? FindByNumber(value.GetBytes()) : letter;
            code++;
        }
    }

    const NPdfValue widthList = file.Get(font, "Widths");
    const qint64 first = file.Get(font, "FirstChar").GetInteger();
    for(size_t index = 0; index < widthList.GetItems().size() && index < this->simpleLetters.size(); index++)
    {
        this->widths.insert(static_cast<quint32>(first + static_cast<qint64>(index)), file.Resolve(widthList.GetItems()[index]).GetNumber());
    }
    if(font.Get("Subtype").IsName("Type3"))
    {
        const NPdfValue matrix = file.Get(font, "FontMatrix");
        this->widthScale = matrix.GetItems().empty() ? this->widthScale : file.Resolve(matrix.GetItems().front()).GetNumber(this->widthScale);
    }
    else if(widthList.GetItems().empty())
    {
        const std::span<const quint16> standard = NPdfLetters::GetTable(NTable::WIDTHS);
        for(size_t letter = 0; letter < standard.size(); letter++)
        {
            this->widths.insert(static_cast<quint32>(letter), name.contains("Courier") ? TYPEWRITER_WIDTH : standard[letter]);
        }
    }
    this->otherWidth = file.Get(descriptor, "MissingWidth").GetNumber();
}

// A Type 1 font starts with lines such as "dup 65 /A put".
void NPdfFont::LoadOwnNames(const QByteArray& program)
{
    NPdfParser parser(program, std::max<qsizetype>(program.indexOf("/Encoding"), 0));
    const qsizetype end = program.indexOf("eexec");
    NPdfValue previous;
    NPdfValue before;
    while(parser.GetPos() < end)
    {
        const NPdfValue value = parser.Read(false);
        const bool isLast = value.GetKind() == NPdfKind::FINISH || value.IsWord("def") || value.IsWord("readonly") || value.IsWord("StandardEncoding");
        if(isLast)
        {
            break;
        }
        const qint64 code = before.GetInteger(-1);
        if(value.IsWord("put") && previous.GetKind() == NPdfKind::NAME && code >= 0 && code < static_cast<qint64>(this->simpleLetters.size()))
        {
            this->simpleLetters[static_cast<size_t>(code)] = NPdfLetters::Find(previous.GetBytes());
        }
        before = previous;
        previous = value;
    }
}

void NPdfFont::LoadLarge(const NPdfFile& file, const NPdfValue& font)
{
    struct NLibrary
    {
        QByteArrayView name;
        NTable table;
    };
    struct NCodes
    {
        QByteArrayView name;
        unsigned codePage;
    };
    constexpr std::array LIBRARIES{ NLibrary{ "Korea1", NTable::KOREAN }, NLibrary{ "KR", NTable::KOREAN }, NLibrary{ "GB1", NTable::CHINESE }, NLibrary{ "CNS1", NTable::TRADITIONAL_CHINESE }, NLibrary{ "Japan1", NTable::JAPANESE } };
    constexpr std::array CODES{ NCodes{ "KSC", NNameDecoder::KOREAN }, NCodes{ "GB", NNameDecoder::CHINESE }, NCodes{ "B5", NNameDecoder::TRADITIONAL_CHINESE }, NCodes{ "ETen", NNameDecoder::TRADITIONAL_CHINESE }, NCodes{ "HKscs", NNameDecoder::TRADITIONAL_CHINESE }, NCodes{ "RKSJ", NNameDecoder::JAPANESE } };
    const NPdfValue list = file.Get(font, "DescendantFonts");
    const NPdfValue part = list.GetItems().empty() ? NPdfValue() : file.Resolve(list.GetItems().front());
    this->coding = NCoding::DOUBLE;
    const NPdfObject encoding = file.Follow(font.Get("Encoding"));
    if(encoding.HasStream())
    {
        LoadMap(file.UnpackAll(encoding), true);
    }
    else if(encoding.value.GetBytes().contains("UCS2") || encoding.value.GetBytes().contains("UTF16"))
    {
        this->coding = NCoding::WIDE;
    }
    else
    {
        for(const NCodes& codes : CODES)
        {
            if(encoding.value.GetBytes().contains(codes.name))
            {
                this->coding = NCoding::PAGE;
                this->codePage = codes.codePage;
                break;
            }
        }
    }
    const QByteArray library = file.Get(file.Get(part, "CIDSystemInfo"), "Ordering").GetBytes();
    for(const NLibrary& known : LIBRARIES)
    {
        if(library == known.name)
        {
            this->numberLetters = NPdfLetters::GetTable(known.table);
        }
    }
    if(this->numberLetters.empty() && font.Get("ToUnicode").GetKind() == NPdfKind::NOTHING)
    {
        const NPdfValue descriptor = file.Get(part, "FontDescriptor");
        const NPdfObject trueType = file.Follow(descriptor.Get("FontFile2"));
        const NPdfObject openType = file.Follow(descriptor.Get("FontFile3"));
        const NPdfObject glyphNumbers = file.Follow(part.Get("CIDToGIDMap"));
        LoadGlyphs(file.UnpackAll(trueType.HasStream() ? trueType : openType), glyphNumbers.HasStream() ? file.UnpackAll(glyphNumbers) : QByteArray());
    }
    this->otherWidth = file.Get(part, "DW").GetNumber(EM);
    LoadWidths(file, file.Get(part, "W"));
}

void NPdfFont::LoadGlyphs(const QByteArray& program, const QByteArray& glyphNumbers)
{
    constexpr quint64 HEAD_SIZE = 6;
    constexpr quint16 WINDOWS = 3;
    constexpr quint16 SEGMENTS = 4; // the kinds of tables
    constexpr quint16 GROUPS = 12;
    QHash<quint32, char32_t> found;
    try
    {
        NByteParser font(program);
        font.Skip(sizeof(quint32));
        const quint16 count = font.ReadBe16();
        font.Skip(HEAD_SIZE);
        quint32 start = 0;
        for(quint16 table = 0; table < count && start == 0; table++)
        {
            const bool isMap = font.ReadBytes(sizeof(quint32)) == "cmap";
            font.Skip(sizeof(quint32));
            start = isMap ? font.ReadBe32() : 0;
            font.Skip(isMap ? sizeof(quint32) : 2 * sizeof(quint32));
        }
        if(start == 0)
        {
            return;
        }
        NByteParser list(program.mid(start));
        list.Skip(sizeof(quint16));
        const quint16 maps = list.ReadBe16();
        for(quint16 map = 0; map < maps; map++)
        {
            const quint16 system = list.ReadBe16();
            list.Skip(sizeof(quint16));
            NByteParser parser(program.mid(start).mid(list.ReadBe32()));
            const quint16 kind = parser.ReadBe16();
            if(system != 0 && system != WINDOWS)
            {
                continue;
            }
            if(kind == SEGMENTS)
            {
                parser.Skip(2 * sizeof(quint16));
                const quint16 size = parser.ReadBe16(); // of each of the four lists, in bytes
                parser.Skip(3 * sizeof(quint16));
                const quint64 ends = parser.GetPos();
                for(quint16 segment = 0; segment < size; segment += 2)
                {
                    parser.Seek(ends + segment);
                    const quint16 last = parser.ReadBe16();
                    parser.Seek(ends + size + 2 + segment);
                    const quint16 first = parser.ReadBe16();
                    parser.Seek(ends + 2 * size + 2 + segment);
                    const quint16 shift = parser.ReadBe16();
                    parser.Seek(ends + 3 * size + 2 + segment);
                    const quint16 offset = parser.ReadBe16();
                    for(quint32 code = first; code <= last && code != std::numeric_limits<quint16>::max(); code++)
                    {
                        quint16 glyph = static_cast<quint16>(code + shift);
                        if(offset != 0)
                        {
                            parser.Seek(ends + 3 * size + 2 + segment + offset + 2 * (code - first));
                            glyph = parser.ReadBe16();
                            glyph = glyph != 0 ? static_cast<quint16>(glyph + shift) : 0;
                        }
                        if(!found.contains(glyph))
                        {
                            found.insert(glyph, code);
                        }
                    }
                }
            }
            else if(kind == GROUPS)
            {
                parser.Skip(sizeof(quint16) + 2 * sizeof(quint32));
                const quint32 groups = parser.ReadBe32();
                for(quint32 group = 0; group < groups; group++)
                {
                    const quint32 first = parser.ReadBe32();
                    const quint32 last = parser.ReadBe32();
                    const quint32 glyph = parser.ReadBe32();
                    for(quint32 code = first; code <= last && code <= QChar::LastValidCodePoint; code++)
                    {
                        if(!found.contains(glyph + code - first))
                        {
                            found.insert(glyph + code - first, code);
                        }
                    }
                }
            }
        }
    }
    catch(const NArchiveError&)
    {
        // The letters up to here still help.
    }
    if(glyphNumbers.isEmpty())
    {
        this->glyphLetters = found;
    }
    for(qsizetype number = 0; number * 2 + 1 < glyphNumbers.size(); number++)
    {
        const auto letter = found.constFind(qFromBigEndian<quint16>(glyphNumbers.constData() + number * 2));
        if(letter != found.cend())
        {
            this->glyphLetters.insert(static_cast<quint32>(number), *letter);
        }
    }
}

// 1 [500 600] for a few letters in a row, or 1 10 500 for many with the same width
void NPdfFont::LoadWidths(const NPdfFile& file, const NPdfValue& widths)
{
    const std::span<const NPdfValue> items = widths.GetItems();
    size_t index = 0;
    while(index + 1 < items.size())
    {
        const quint32 first = static_cast<quint32>(file.Resolve(items[index]).GetInteger());
        const NPdfValue second = file.Resolve(items[index + 1]);
        index += 2;
        if(second.GetKind() == NPdfKind::LIST)
        {
            quint32 number = first;
            for(const NPdfValue& width : second.GetItems())
            {
                this->widths.insert(number, file.Resolve(width).GetNumber());
                number++;
            }
        }
        else if(index < items.size())
        {
            const qint64 last = std::min<qint64>(second.GetInteger(), std::numeric_limits<quint16>::max());
            const double width = file.Resolve(items[index]).GetNumber();
            index++;
            for(qint64 number = first; number <= last && this->widths.size() < MAX_ITEMS; number++)
            {
                this->widths.insert(static_cast<quint32>(number), width);
            }
        }
    }
}

void NPdfFont::LoadMap(const QByteArray& map, const bool isNumbers)
{
    NPdfParser parser(map);
    std::vector<NPdfValue> values;
    const auto add = [this, isNumbers](quint32 code, const NPdfValue& target, quint32 step)
    {
        if(isNumbers)
        {
            this->numbers.insert(code, static_cast<quint32>(target.GetInteger()) + step);
        }
        else
        {
            QString text = ToText(target.GetBytes());
            if(!text.isEmpty())
            {
                text.back() = QChar(static_cast<char16_t>(text.back().unicode() + step));
                text.remove(QChar(0));
                this->letters.insert(code, text);
            }
        }
    };
    quint32 count = 0;
    for(NPdfValue value = parser.Read(false); value.GetKind() != NPdfKind::FINISH; value = parser.Read(false))
    {
        if(value.GetKind() != NPdfKind::WORD)
        {
            values.push_back(value);
            continue;
        }
        if(value.IsWord("endcodespacerange") && isNumbers && !values.empty())
        {
            this->coding = NCoding::MIXED;
            for(size_t index = 0; index + 1 < values.size(); index += 2)
            {
                const quint32 last = ToNumber(values[index + 1].GetBytes());
                for(quint32 code = ToNumber(values[index].GetBytes()); values[index].GetBytes().size() == 1 && code <= last && code < this->singleCodes.size(); code++)
                {
                    this->singleCodes[code] = true;
                }
            }
        }
        else if(value.IsWord("endbfchar") || value.IsWord("endcidchar"))
        {
            for(size_t index = 0; index + 1 < values.size(); index += 2)
            {
                add(ToNumber(values[index].GetBytes()), values[index + 1], 0);
            }
        }
        else if(value.IsWord("endbfrange") || value.IsWord("endcidrange"))
        {
            for(size_t index = 0; index + 2 < values.size(); index += 3)
            {
                const quint32 first = ToNumber(values[index].GetBytes());
                const quint32 last = ToNumber(values[index + 1].GetBytes());
                const std::span<const NPdfValue> targets = values[index + 2].GetItems();
                const bool isList = values[index + 2].GetKind() == NPdfKind::LIST;
                for(quint32 step = 0; first <= last && step <= last - first && count < MAX_ITEMS && (!isList || step < targets.size()); step++)
                {
                    add(first + step, isList ? targets[step] : values[index + 2], isList ? 0 : step);
                    count++;
                }
            }
        }
        values.clear();
    }
}

qsizetype NPdfFont::ReadCode(const QByteArray& bytes, const qsizetype pos, quint32& code) const
{
    constexpr quint8 FIRST_LEAD = 0x81;
    constexpr quint8 FIRST_KANA = 0xA0;
    constexpr quint8 LAST_KANA = 0xDF;
    const quint8 first = static_cast<quint8>(bytes[pos]);
    bool isDouble = this->coding == NCoding::DOUBLE || this->coding == NCoding::WIDE;
    if(this->coding == NCoding::MIXED)
    {
        isDouble = !this->singleCodes[first];
    }
    else if(this->coding == NCoding::PAGE)
    {
        const bool isKana = this->codePage == NNameDecoder::JAPANESE && first >= FIRST_KANA && first <= LAST_KANA;
        isDouble = first >= FIRST_LEAD && !isKana;
    }
    const qsizetype size = isDouble && pos + 1 < bytes.size() ? 2 : 1;
    code = ToNumber(bytes.sliced(pos, size));
    return size;
}

QString NPdfFont::GetLetter(const quint32 code, const quint32 number, const QByteArray& bytes) const
{
    const auto known = this->letters.constFind(code);
    QString letter;
    if(known != this->letters.cend())
    {
        letter = *known;
    }
    else if(this->coding == NCoding::WIDE)
    {
        letter = QChar(static_cast<char16_t>(code));
    }
    else if(this->coding == NCoding::PAGE)
    {
        letter = NNameDecoder::Convert(bytes, this->codePage).value_or(QString());
    }
    else if(!this->numberLetters.empty())
    {
        letter = number < this->numberLetters.size() && this->numberLetters[number] != 0 ? QString(QChar(this->numberLetters[number])) : QString();
    }
    else if(!this->glyphLetters.isEmpty())
    {
        const char32_t found = this->glyphLetters.value(number, 0);
        letter = found != 0 ? QString::fromUcs4(&found, 1) : QString();
    }
    else if(this->coding == NCoding::SINGLE && code < this->simpleLetters.size())
    {
        letter = this->simpleLetters[code];
    }
    return letter;
}

std::vector<NPdfGlyph> NPdfFont::Decode(const QByteArray& bytes) const
{
    std::vector<NPdfGlyph> glyphs;
    for(qsizetype pos = 0; pos < bytes.size();)
    {
        quint32 code = 0;
        const qsizetype size = ReadCode(bytes, pos, code);
        const quint32 number = this->numbers.value(code, code);
        NPdfGlyph glyph;
        glyph.text = GetLetter(code, number, bytes.sliced(pos, size));
        // The numbers in the font are not known for code pages, where wide letters have two bytes.
        const bool isNumber = this->coding != NCoding::PAGE && this->coding != NCoding::WIDE;
        const double width = isNumber ? this->widths.value(number, this->otherWidth) : size == 2 && code >= (1U << BYTE_BITS) ? EM
                                                                                                                              : EM / 2;
        glyph.width = width * this->widthScale;
        glyph.isSpace = size == 1 && code == ' ';
        glyphs.push_back(std::move(glyph));
        pos += size;
    }
    return glyphs;
}

}
