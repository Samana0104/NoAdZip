#include "NObjectSymbols.h"

#include <QtEndian>

#include "NArchiveError.h"
#include "NByteParser.h"

namespace NoAdZip
{

namespace
{

// The text that starts here
[[nodiscard]] QByteArray GetText(const QByteArray& file, quint64 pos)
{
    QByteArray text;
    if(pos < static_cast<quint64>(file.size()))
    {
        text = file.sliced(static_cast<qsizetype>(pos));
        text.truncate(static_cast<qsizetype>(qstrnlen(text.constData(), static_cast<size_t>(text.size()))));
    }
    return text;
}

}

std::vector<QByteArray> NObjectSymbols::Read(const QByteArray& file)
{
    std::vector<QByteArray> names;
    try
    {
        names = file.startsWith("\x7F"
                                "ELF")
                    ? ReadElf(file)
                    : ReadWindows(file);
    }
    catch(const NArchiveError&)
    {
        names.clear(); // Any file can be in an archive, also a damaged one.
    }
    return names;
}

std::vector<QByteArray> NObjectSymbols::ReadElf(const QByteArray& file)
{
    constexpr qsizetype CLASS_POS = 4;
    constexpr qsizetype ORDER_POS = 5;
    constexpr char IS_64_BIT = 2;
    constexpr char IS_BIG_ENDIAN = 2;
    constexpr quint32 SYMBOL_TABLE = 2;
    constexpr int BINDING_SHIFT = 4;
    constexpr quint8 GLOBAL = 1;
    constexpr quint8 WEAK = 2;
    const QByteArray start = file.first(std::min<qsizetype>(file.size(), 16)).leftJustified(16, '\0');
    const bool is64 = start.at(CLASS_POS) == IS_64_BIT;
    const bool isBig = start.at(ORDER_POS) == IS_BIG_ENDIAN;
    NByteParser parser(file);
    const auto read16 = [&parser, isBig]
    {
        return isBig ? parser.ReadBe16() : parser.ReadLe16();
    };
    const auto read32 = [&parser, isBig]
    {
        return isBig ? parser.ReadBe32() : parser.ReadLe32();
    };
    const auto readPlace = [&parser, is64, isBig]
    {
        const quint64 wide = is64 ? (isBig ? parser.ReadBe64() : parser.ReadLe64()) : 0;
        return is64 ? wide : isBig ? quint64{ parser.ReadBe32() }
                                   : quint64{ parser.ReadLe32() };
    };
    struct NSection
    {
        quint32 kind = 0;
        quint64 offset = 0;
        quint64 size = 0;
        quint32 link = 0;
    };
    parser.Seek(is64 ? 40 : 32);
    const quint64 tablePos = readPlace();
    parser.Seek(is64 ? 58 : 46);
    const quint64 entrySize = read16();
    quint64 count = read16();
    const auto readSection = [&](quint64 index)
    {
        NSection section;
        parser.Seek(tablePos + index * entrySize + sizeof(quint32));
        section.kind = read32();
        parser.Skip(is64 ? 16 : 8);
        section.offset = readPlace();
        section.size = readPlace();
        section.link = read32();
        return section;
    };
    if(tablePos == 0)
    {
        return {};
    }
    if(count == 0) // too many for the field
    {
        count = readSection(0).size;
    }

    std::vector<QByteArray> names;
    for(quint64 index = 0; index < count; index++)
    {
        const NSection section = readSection(index);
        if(section.kind != SYMBOL_TABLE)
        {
            continue;
        }
        const quint64 textPos = readSection(section.link).offset;
        const quint64 symbolSize = is64 ? 24 : 16;
        for(quint64 pos = section.offset; pos + symbolSize <= section.offset + section.size; pos += symbolSize)
        {
            parser.Seek(pos);
            const quint32 nameOffset = read32();
            parser.Skip(is64 ? 0 : 8);
            const quint8 info = parser.ReadU8();
            parser.Skip(1);
            const quint16 home = read16(); // 0 if it has to come from another file
            const quint8 binding = info >> BINDING_SHIFT;
            if(home != 0 && (binding == GLOBAL || binding == WEAK))
            {
                names.push_back(GetText(file, textPos + nameOffset));
            }
        }
    }
    return names;
}

std::vector<QByteArray> NObjectSymbols::ReadImport(const QByteArray& file)
{
    constexpr quint64 KIND_POS = 18;
    constexpr quint64 HEADER_SIZE = 20;
    constexpr quint16 KIND_MASK = 3;
    constexpr quint16 KIND_DATA = 1;
    NByteParser parser(file);
    parser.Seek(KIND_POS);
    const quint16 kind = parser.ReadLe16() & KIND_MASK;
    const QByteArray name = GetText(file, HEADER_SIZE);
    std::vector<QByteArray> names{ "__imp_" + name };
    if(kind != KIND_DATA)
    {
        names.push_back(name);
    }
    return names;
}

std::vector<QByteArray> NObjectSymbols::ReadWindows(const QByteArray& file)
{
    constexpr std::array<quint16, 7> MACHINES = { 0x14C, 0x8664, 0xAA64, 0x1C4, 0x1C0, 0xA641, 0xA64E };
    constexpr quint16 NO_MACHINE = 0;
    constexpr quint16 OTHER_HEADER = 0xFFFF;
    constexpr quint64 TABLE_POS = 8;
    constexpr quint64 BIG_TABLE_POS = 48;
    constexpr quint64 SYMBOL_SIZE = 18;
    constexpr quint64 BIG_SYMBOL_SIZE = 20;
    constexpr quint8 EXTERNAL = 2;
    constexpr quint64 SHORT_NAME_SIZE = 8;
    NByteParser parser(file);
    const quint16 machine = parser.ReadLe16();
    const quint16 second = parser.ReadLe16();
    const quint16 version = parser.ReadLe16();
    const bool isOther = machine == NO_MACHINE && second == OTHER_HEADER;
    if(isOther && version == 0)
    {
        std::vector<QByteArray> imported = ReadImport(file);
        return imported;
    }
    if(!isOther && !std::ranges::any_of(MACHINES, [machine](quint16 known)
                                        {
                                            return known == machine;
                                        }))
    {
        return {};
    }
    if(isOther && version < 2) // for a linker that makes the code later
    {
        return {};
    }

    parser.Seek(isOther ? BIG_TABLE_POS : TABLE_POS);
    const quint64 tablePos = parser.ReadLe32();
    const quint64 count = parser.ReadLe32();
    const quint64 symbolSize = isOther ? BIG_SYMBOL_SIZE : SYMBOL_SIZE;
    const quint64 textPos = tablePos + count * symbolSize;
    std::vector<QByteArray> names;
    quint64 index = 0;
    while(tablePos != 0 && index < count)
    {
        parser.Seek(tablePos + index * symbolSize);
        const QByteArray name = parser.ReadBytes(SHORT_NAME_SIZE);
        const quint32 value = parser.ReadLe32();
        const quint32 home = isOther ? parser.ReadLe32() : parser.ReadLe16(); // 0 if it has to come from another file
        parser.Skip(sizeof(quint16));
        const quint8 kind = parser.ReadU8();
        const quint8 extraCount = parser.ReadU8();
        if(kind == EXTERNAL && (home != 0 || value != 0))
        {
            const bool isShort = qFromLittleEndian<quint32>(name.constData()) != 0;
            names.push_back(isShort ? GetText(name, 0)
                                    : GetText(file, textPos + qFromLittleEndian<quint32>(name.constData() + sizeof(quint32))));
        }
        index += 1 + quint64{ extraCount };
    }
    return names;
}

}
