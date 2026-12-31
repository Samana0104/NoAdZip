#include "NPeParser.h"

#include "NArchiveError.h"
#include "NByteParser.h"

namespace NoAdZip
{

namespace
{

constexpr size_t MAX_RESOURCES = 200000;
constexpr quint64 MAX_NAMES = 4000000; // names and their letters
constexpr quint32 HIGH_BIT = 0x80000000;
constexpr quint64 SECTION_SIZE = 40; // in the table

}

bool NPeResource::Is(NPeType wanted) const
{
    return this->type.text.isEmpty() && this->type.id == static_cast<quint32>(wanted);
}

NPeParser::NPeParser(const NFileReader& file)
    : file(file)
{
    constexpr qsizetype DOS_HEADER_SIZE = 64;
    constexpr quint64 COFF_HEADER_SIZE = 24; // with the signature
    constexpr quint16 MAGIC_32 = 0x10B;
    constexpr quint16 MAGIC_64 = 0x20B;
    constexpr quint32 RESOURCE_INDEX = 2;
    constexpr quint32 SIGNATURE_INDEX = 4;
    constexpr quint64 SYMBOL_SIZE = 18;
    constexpr quint64 MAX_LONG_NAMES = 1024 * 1024;
    const QByteArray dos = file.Peek(0, DOS_HEADER_SIZE);
    if(dos.size() < DOS_HEADER_SIZE || !dos.startsWith("MZ"))
    {
        return;
    }
    NByteParser dosHeader(dos);
    dosHeader.Seek(60);
    const quint64 start = dosHeader.ReadLe32();
    const QByteArray coff = file.Peek(start, COFF_HEADER_SIZE);
    if(coff.size() < static_cast<qsizetype>(COFF_HEADER_SIZE) || !coff.startsWith(QByteArrayLiteral("PE\0\0")))
    {
        return;
    }
    NByteParser header(coff);
    header.Seek(6);
    const quint16 sectionCount = header.ReadLe16();
    header.Skip(4);
    const quint64 symbolPos = header.ReadLe32();
    const quint64 symbolCount = header.ReadLe32();
    const quint16 optionalSize = header.ReadLe16();
    const quint64 tableSize = sectionCount * SECTION_SIZE;
    const QByteArray bytes = file.Peek(start + COFF_HEADER_SIZE, optionalSize + tableSize);
    if(static_cast<quint64>(bytes.size()) < optionalSize + tableSize || optionalSize < sizeof(quint16))
    {
        return;
    }

    NByteParser table(bytes);
    const quint16 magic = table.ReadLe16();
    const quint64 countPos = magic == MAGIC_64 ? 108 : 92;
    const quint64 entryPos = countPos + sizeof(quint32) + RESOURCE_INDEX * 8;
    if((magic != MAGIC_32 && magic != MAGIC_64) || entryPos + 8 > optionalSize)
    {
        return;
    }
    table.Seek(countPos);
    const quint32 directoryCount = table.ReadLe32();
    table.Seek(entryPos);
    const quint32 address = table.ReadLe32();
    this->isProgram = true;
    this->end = start + COFF_HEADER_SIZE + optionalSize + tableSize;
    // The names behind the symbols are for sections with more than 8 letters.
    ReadSections(bytes.sliced(optionalSize), symbolPos != 0 ? file.Peek(symbolPos + symbolCount * SYMBOL_SIZE, MAX_LONG_NAMES) : QByteArray());
    if(symbolPos != 0 && symbolPos + symbolCount * SYMBOL_SIZE + sizeof(quint32) <= file.GetSize())
    {
        const quint64 namesPos = symbolPos + symbolCount * SYMBOL_SIZE;
        const quint64 namesSize = NByteParser(file.ReadBlock(namesPos, sizeof(quint32))).ReadLe32();
        this->end = std::max(this->end, std::min(namesPos + namesSize, file.GetSize()));
    }
    const quint64 signaturePos = countPos + sizeof(quint32) + SIGNATURE_INDEX * 8;
    if(directoryCount > SIGNATURE_INDEX && signaturePos + 8 <= optionalSize)
    {
        // The only directory with a position in the file instead of the memory
        table.Seek(signaturePos);
        const quint64 offset = table.ReadLe32();
        const quint64 size = table.ReadLe32();
        const bool isValid = offset >= this->end && offset <= file.GetSize() && size <= file.GetSize() - offset;
        this->signature = isValid ? NExtent{ offset, size } : NExtent();
    }
    if(directoryCount > RESOURCE_INDEX && address != 0)
    {
        constexpr quint64 DIRECTORY_SIZE = 16;
        this->root = FindOffset(address, DIRECTORY_SIZE);
    }
}

void NPeParser::ReadSections(const QByteArray& table, const QByteArray& longNames)
{
    constexpr qsizetype NAME_SIZE = 8;
    NByteParser bytes(table);
    while(bytes.GetLeft() >= SECTION_SIZE)
    {
        const quint64 position = bytes.GetPos();
        NPeSection section;
        QByteArray name = bytes.ReadBytes(NAME_SIZE);
        name.truncate(static_cast<qsizetype>(qstrnlen(name.constData(), NAME_SIZE)));
        // "/123" is a position in the table of long names.
        bool isLong = false;
        const qsizetype longPos = name.startsWith('/') ? name.sliced(1).toUInt(&isLong) : 0;
        if(isLong && longPos < longNames.size())
        {
            name = longNames.sliced(longPos);
            name.truncate(static_cast<qsizetype>(qstrnlen(name.constData(), static_cast<size_t>(name.size()))));
        }
        section.name = name.isEmpty() ? QStringLiteral("section-%1").arg(this->sections.size() + 1) : QString::fromUtf8(name);
        bytes.Skip(4);
        section.address = bytes.ReadLe32();
        section.data.size = bytes.ReadLe32();
        section.data.offset = bytes.ReadLe32();
        if(section.data.size > 0)
        {
            this->end = std::max(this->end, section.data.offset + section.data.size);
        }
        this->sections.push_back(std::move(section));
        bytes.Seek(position + SECTION_SIZE);
    }
}

bool NPeParser::IsProgram() const
{
    return this->isProgram;
}

const std::vector<NPeSection>& NPeParser::GetSections() const
{
    return this->sections;
}

NExtent NPeParser::GetSignature() const
{
    return this->signature;
}

quint64 NPeParser::GetEnd() const
{
    return this->end;
}

std::optional<quint64> NPeParser::FindOffset(quint64 address, quint64 size) const
{
    for(const NPeSection& section : this->sections)
    {
        const bool isInside = address >= section.address && address - section.address < section.data.size;
        if(!isInside)
        {
            continue;
        }
        const quint64 offset = section.data.offset + (address - section.address);
        const bool isStored = size <= section.data.size - (address - section.address) && offset <= this->file.GetSize() && size <= this->file.GetSize() - offset;
        return isStored ? std::optional(offset) : std::nullopt;
    }
    return std::nullopt;
}

std::vector<NPeParser::NNode> NPeParser::ReadDirectory(quint32 offset, quint64& left) const
{
    constexpr quint64 HEADER_SIZE = 16;
    constexpr quint64 ENTRY_SIZE = 8;
    const quint64 start = *this->root + offset;
    NByteParser header(this->file.ReadBlock(start, HEADER_SIZE));
    header.Seek(12);
    const quint64 namedCount = header.ReadLe16();
    const quint64 count = namedCount + header.ReadLe16();
    const auto spend = [&left](quint64 amount)
    {
        if(amount > left)
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
        left -= amount;
    };
    spend(count);
    NByteParser table(this->file.ReadBlock(start + HEADER_SIZE, count * ENTRY_SIZE));
    std::vector<NNode> nodes;
    for(quint64 index = 0; index < count; index++)
    {
        NNode node{};
        const quint32 name = table.ReadLe32();
        const quint32 target = table.ReadLe32();
        node.offset = target & ~HIGH_BIT;
        node.isDirectory = (target & HIGH_BIT) != 0;
        node.name.id = name;
        if(name & HIGH_BIT)
        {
            const quint64 textPos = *this->root + (name & ~HIGH_BIT);
            const quint64 length = NByteParser(this->file.ReadBlock(textPos, sizeof(quint16))).ReadLe16();
            spend(length);
            NByteParser letters(this->file.ReadBlock(textPos + sizeof(quint16), length * sizeof(char16_t)));
            node.name.id = 0;
            for(quint64 letter = 0; letter < length; letter++)
            {
                node.name.text += QChar(letters.ReadLe16());
            }
        }
        nodes.push_back(std::move(node));
    }
    return nodes;
}

std::vector<NPeResource> NPeParser::FindResources() const
{
    // The tree always has three levels: type, name and language.
    std::vector<NPeResource> resources;
    quint64 left = MAX_NAMES;
    const std::vector<NNode> types = this->root ? ReadDirectory(0, left) : std::vector<NNode>();
    for(const NNode& type : types)
    {
        const std::vector<NNode> names = type.isDirectory ? ReadDirectory(type.offset, left) : std::vector<NNode>();
        for(const NNode& name : names)
        {
            const std::vector<NNode> languages = name.isDirectory ? ReadDirectory(name.offset, left) : std::vector<NNode>();
            for(const NNode& language : languages)
            {
                if(language.isDirectory)
                {
                    ThrowDamaged();
                }
                if(resources.size() >= MAX_RESOURCES)
                {
                    throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
                }
                NByteParser leaf(this->file.ReadBlock(*this->root + language.offset, 8));
                const quint32 address = leaf.ReadLe32();
                const quint32 size = leaf.ReadLe32();
                const std::optional<quint64> offset = FindOffset(address, size);
                resources.push_back({ type.name, name.name, language.name.id, { offset.value_or(0), size }, offset.has_value() });
            }
        }
    }
    return resources;
}

}
