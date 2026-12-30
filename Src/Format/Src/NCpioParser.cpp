#include "NCpioParser.h"

#include "NByteParser.h"
#include "NNameDecoder.h"
#include "NTimeDecoder.h"
#include "NUnixMode.h"

namespace NoAdZip
{

namespace
{

constexpr QByteArrayView LITTLE_ENDIAN_MAGIC("\xC7\x71"); // 070707
constexpr QByteArrayView BIG_ENDIAN_MAGIC("\x71\xC7");
constexpr size_t NEW_ALIGNMENT = 4;
constexpr size_t BINARY_ALIGNMENT = 2;
constexpr quint64 MAX_NAME_SIZE = 64 * 1024;

quint64 ReadDigits(NInputBuffer& input, size_t size, int base)
{
    const QByteArray digits = input.ReadBytes(size);
    bool isOk = false;
    const quint64 value = digits.trimmed().toULongLong(&isOk, base);
    if(!isOk)
    {
        ThrowDamaged();
    }
    return value;
}

}

NCpioParser::NCpioParser(const NContainer& container)
    : container(container)
{
}

bool NCpioParser::IsMatch(const QByteArray& head)
{
    if(head.size() < static_cast<qsizetype>(MAGIC_SIZE))
    {
        return false;
    }
    const bool isText = head.startsWith("070701") || head.startsWith("070702") || head.startsWith("070707");
    const bool isBinary = head.startsWith(LITTLE_ENDIAN_MAGIC) || head.startsWith(BIG_ENDIAN_MAGIC);
    return isText || isBinary;
}

NArchiveReaderPtr NCpioParser::Parse()
{
    this->reader = std::make_unique<NPackedReader>();
    this->input = std::make_unique<NInputBuffer>(this->container.Open());
    try
    {
        ReadEntries();
        std::array<quint8, 16 * 1024> rest;
        while(this->input->ReadSome(rest.data(), rest.size()) > 0)
        {
        }
        this->container.Finish(*this->reader);
    }
    catch(const NArchiveError& error)
    {
        const bool isUsable = !this->reader->GetEntries().isEmpty() && error.GetKind() != NArchiveErrorKind::CANCELED;
        if(!isUsable)
        {
            throw;
        }
        this->reader->SetListError(error);
    }
    ResolveHardLinks();
    this->reader->RemoveReplaced();
    return std::move(this->reader);
}

void NCpioParser::Align(quint64 alignment)
{
    this->input->Skip((0 - this->input->GetOffset()) % alignment);
}

void NCpioParser::ReadBinary(NHeader& header, bool isBigEndian)
{
    // The magic number was already read.
    constexpr size_t FIELDS_SIZE = 24;
    NByteParser parser(this->input->ReadBytes(FIELDS_SIZE));
    const auto readShort = [&parser, isBigEndian]
    {
        const quint32 value = isBigEndian ? parser.ReadBe16() : parser.ReadLe16();
        return value;
    };
    // The high half comes first, whatever the byte order is.
    const auto readLong = [&readShort]
    {
        const quint32 high = readShort();
        return (high << 16) | readShort();
    };
    header.device = readShort();
    header.inode = readShort();
    header.mode = readShort();
    parser.Skip(2 * sizeof(quint16)); // owner
    header.linkCount = readShort();
    parser.Skip(sizeof(quint16));
    header.modified = static_cast<qint64>(readLong());
    const quint32 nameSize = readShort();
    header.size = readLong();
    header.alignment = BINARY_ALIGNMENT;
    header.name = this->input->ReadBytes(nameSize);
}

bool NCpioParser::ReadHeader(NHeader& header)
{
    header = {};
    this->input->Fill();
    if(this->input->end - this->input->pos < static_cast<ptrdiff_t>(MAGIC_SIZE))
    {
        ThrowDamaged(); // the last entry is missing
    }
    const QByteArray magic(reinterpret_cast<const char*>(this->input->pos), MAGIC_SIZE);
    if(magic == "070701" || magic == "070702")
    {
        constexpr size_t DIGITS = 8;
        this->input->Skip(MAGIC_SIZE);
        std::array<quint64, 13> fields{};
        for(quint64& field : fields)
        {
            field = ReadDigits(*this->input, DIGITS, 16);
        }
        header.inode = fields[0];
        header.mode = static_cast<quint32>(fields[1]);
        header.linkCount = fields[4];
        header.modified = static_cast<qint64>(fields[5]);
        header.size = fields[6];
        header.device = (fields[7] << 32) | fields[8];
        if(fields[11] > MAX_NAME_SIZE)
        {
            ThrowDamaged();
        }
        header.alignment = NEW_ALIGNMENT;
        header.name = this->input->ReadBytes(static_cast<size_t>(fields[11]));
    }
    else if(magic == "070707")
    {
        this->input->Skip(MAGIC_SIZE);
        header.device = ReadDigits(*this->input, 6, 8);
        header.inode = ReadDigits(*this->input, 6, 8);
        header.mode = static_cast<quint32>(ReadDigits(*this->input, 6, 8));
        this->input->Skip(12); // owner
        header.linkCount = ReadDigits(*this->input, 6, 8);
        this->input->Skip(6);
        header.modified = static_cast<qint64>(ReadDigits(*this->input, 11, 8));
        const quint64 nameSize = ReadDigits(*this->input, 6, 8);
        header.size = ReadDigits(*this->input, 11, 8);
        header.name = this->input->ReadBytes(static_cast<size_t>(nameSize));
    }
    else if(IsMatch(magic))
    {
        this->input->Skip(sizeof(quint16));
        ReadBinary(header, magic.startsWith(BIG_ENDIAN_MAGIC));
    }
    else
    {
        ThrowDamaged();
    }
    if(header.name.contains('\0'))
    {
        header.name.truncate(header.name.indexOf('\0'));
    }
    Align(header.alignment);
    return header.name != "TRAILER!!!";
}

void NCpioParser::ReadEntries()
{
    NHeader header;
    while(ReadHeader(header))
    {
        ReadEntry(header);
        Align(header.alignment);
    }
}

void NCpioParser::ReadEntry(const NHeader& header)
{
    const NUnixMode mode(header.mode);
    NArchiveEntry entry;
    entry.path = NNameDecoder::Decode(header.name);
    entry.modified = NTimeDecoder::FromUnix(header.modified);
    entry.isDirectory = mode.IsDirectory();
    if(mode.IsSymLink())
    {
        if(header.size > MAX_NAME_SIZE)
        {
            ThrowDamaged();
        }
        entry.linkTarget = NNameDecoder::Decode(this->input->ReadBytes(static_cast<size_t>(header.size)));
        this->reader->AddEntry(std::move(entry));
    }
    else if(mode.IsFile() || mode.IsDirectory())
    {
        entry.size = static_cast<qint64>(entry.isDirectory ? 0 : header.size);
        entry.isExecutable = mode.IsExecutable();
        if(entry.isDirectory)
        {
            this->reader->AddEntry(std::move(entry));
        }
        else
        {
            NPackedFile file;
            file.offset = this->input->GetOffset();
            file.size = header.size;
            if(header.linkCount > 1)
            {
                NLinkGroup& links = this->linkGroups[{ header.device, header.inode }];
                const qsizetype index = this->reader->GetEntries().size();
                if(header.size > 0)
                {
                    links.dataEntry = index;
                }
                else
                {
                    links.emptyEntries.push_back(index);
                }
            }
            this->container.AddFile(*this->reader, std::move(entry), std::move(file));
        }
        this->input->Skip(header.size);
    }
    else
    {
        this->input->Skip(header.size); // devices and pipes
    }
}

void NCpioParser::ResolveHardLinks()
{
    for(const NLinkGroup& links : std::as_const(this->linkGroups))
    {
        if(links.dataEntry < 0)
        {
            continue;
        }
        for(const qsizetype index : links.emptyEntries)
        {
            this->reader->MakeHardLink(index, links.dataEntry);
        }
    }
}

}
