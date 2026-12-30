#include "NTarParser.h"

#include "NByteParser.h"
#include "NNameDecoder.h"
#include "NTimeDecoder.h"
#include "NUnixMode.h"

namespace NoAdZip
{

namespace
{

// Positions of the fields in a header block
constexpr qsizetype NAME_POS = 0;
constexpr qsizetype NAME_SIZE = 100;
constexpr qsizetype MODE_POS = 100;
constexpr qsizetype MODE_SIZE = 8;
constexpr qsizetype SIZE_POS = 124;
constexpr qsizetype SIZE_SIZE = 12;
constexpr qsizetype TIME_POS = 136;
constexpr qsizetype TIME_SIZE = 12;
constexpr qsizetype CHECKSUM_POS = 148;
constexpr qsizetype CHECKSUM_SIZE = 8;
constexpr qsizetype TYPE_POS = 156;
constexpr qsizetype LINK_POS = 157;
constexpr qsizetype MAGIC_POS = 257;
constexpr qsizetype PREFIX_POS = 345;
constexpr qsizetype PREFIX_SIZE = 155;
constexpr qsizetype STAR_PREFIX_SIZE = 131;
constexpr qsizetype STAR_MAGIC_POS = 508;

// Sparse files of GNU tar
constexpr qsizetype GNU_PIECES_POS = 386;
constexpr int GNU_HEADER_PIECES = 4;
constexpr qsizetype GNU_MORE_POS = 482;
constexpr qsizetype GNU_REAL_SIZE_POS = 483;
constexpr int GNU_BLOCK_PIECES = 21;
constexpr qsizetype GNU_BLOCK_MORE_POS = 504;

constexpr quint64 MAX_TEXT_SIZE = 16 * 1024 * 1024; // of long names and pax records
constexpr size_t MAX_PIECES = 1024 * 1024;

QByteArray GetText(const QByteArray& block, qsizetype pos, qsizetype size)
{
    const QByteArray field = block.mid(pos, size);
    const qsizetype end = field.indexOf('\0');
    return end < 0 ? field : field.first(end);
}

// Octal digits, or a binary number if the highest bit is set
qint64 GetNumber(const QByteArray& block, qsizetype pos, qsizetype size)
{
    const quint8 first = static_cast<quint8>(block.at(pos));
    quint64 value = 0;
    if((first & 0x80) != 0)
    {
        value = (first & 0x40) != 0 ? ~quint64{ 0 } : 0;
        value = (value << 6) | (first & 0x3F);
        for(qsizetype index = 1; index < size; index++)
        {
            value = (value << 8) | static_cast<quint8>(block.at(pos + index));
        }
    }
    else
    {
        const QByteArray digits = GetText(block, pos, size).trimmed();
        for(const char digit : digits)
        {
            if(digit < '0' || digit > '7')
            {
                break;
            }
            value = (value << 3) | static_cast<quint64>(digit - '0');
        }
    }
    return static_cast<qint64>(value);
}

quint64 ToNumber(const QByteArray& text)
{
    bool isOk = false;
    const quint64 value = text.toULongLong(&isOk);
    if(!isOk)
    {
        ThrowDamaged();
    }
    return value;
}

}

NTarParser::NTarParser(const NContainer& container)
    : container(container)
{
}

bool NTarParser::HasValidChecksum(const QByteArray& block)
{
    // The checksum field counts as spaces. Some old programs added signed bytes.
    qint64 sum = 0;
    qint64 signedSum = 0;
    for(qsizetype index = 0; index < block.size(); index++)
    {
        const bool isChecksum = index >= CHECKSUM_POS && index < CHECKSUM_POS + CHECKSUM_SIZE;
        const char byte = isChecksum ? ' ' : block.at(index);
        sum += static_cast<quint8>(byte);
        signedSum += static_cast<qint8>(byte);
    }
    const qint64 expected = GetNumber(block, CHECKSUM_POS, CHECKSUM_SIZE);
    return expected == sum || expected == signedSum;
}

bool NTarParser::IsMatch(const QByteArray& head)
{
    if(head.size() < static_cast<qsizetype>(BLOCK_SIZE) || head.at(NAME_POS) == '\0')
    {
        return false;
    }
    const bool isMatch = HasValidChecksum(head.first(BLOCK_SIZE));
    return isMatch;
}

NArchiveReaderPtr NTarParser::Parse()
{
    this->reader = std::make_unique<NPackedReader>();
    this->input = std::make_unique<NInputBuffer>(this->container.Open());
    try
    {
        ReadEntries();
        // Decode the rest too, so that wrong checksums at the end of packed data are found.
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
    this->reader->RemoveReplaced();
    return std::move(this->reader);
}

bool NTarParser::ReadHeader(NHeader& header)
{
    if(this->input->IsAtEnd())
    {
        return false;
    }
    header = {};
    header.block = this->input->ReadBytes(BLOCK_SIZE);
    if(std::ranges::all_of(header.block, [](char byte)
                           {
                               return byte == '\0';
                           }))
    {
        return false;
    }
    if(!HasValidChecksum(header.block))
    {
        ThrowDamaged();
    }

    header.type = header.block.at(TYPE_POS);
    header.name = GetText(header.block, NAME_POS, NAME_SIZE);
    header.linkName = GetText(header.block, LINK_POS, NAME_SIZE);
    header.mode = static_cast<quint32>(GetNumber(header.block, MODE_POS, MODE_SIZE));
    header.modified = GetNumber(header.block, TIME_POS, TIME_SIZE);
    const qint64 size = GetNumber(header.block, SIZE_POS, SIZE_SIZE);
    if(size < 0)
    {
        ThrowDamaged();
    }
    header.size = static_cast<quint64>(size);

    // GNU tar uses the place of the prefix for other data.
    if(header.block.mid(MAGIC_POS, 6) == QByteArrayView("ustar\0", 6))
    {
        const bool isStar = header.block.mid(STAR_MAGIC_POS, 4) == QByteArrayView("tar\0", 4);
        const QByteArray prefix = GetText(header.block, PREFIX_POS, isStar ? STAR_PREFIX_SIZE : PREFIX_SIZE);
        if(!prefix.isEmpty())
        {
            header.name = prefix + '/' + header.name;
        }
    }
    return true;
}

void NTarParser::ReadEntries()
{
    NHeader header;
    while(ReadHeader(header))
    {
        switch(header.type)
        {
        case 'x':
        case 'X':
            ReadPaxRecords(header.size);
            break;
        case 'g':
            // Records for all entries that follow. They hold comments, never something that is needed.
            static_cast<void>(ReadText(header.size));
            this->isPax = true;
            break;
        case 'L':
            this->longName = ReadText(header.size);
            break;
        case 'K':
            this->longLinkName = ReadText(header.size);
            break;
        default:
            ReadEntry(header);
            this->records.clear();
            this->longName.clear();
            this->longLinkName.clear();
            this->pieces.clear();
            break;
        }
    }
}

QByteArray NTarParser::ReadText(quint64 size)
{
    if(size > MAX_TEXT_SIZE)
    {
        ThrowDamaged();
    }
    const QByteArray data = this->input->ReadBytes(static_cast<size_t>(size));
    SkipToBlock();
    const qsizetype end = data.indexOf('\0');
    return end < 0 ? data : data.first(end);
}

void NTarParser::SkipToBlock()
{
    this->input->Skip((0 - this->input->GetOffset()) % BLOCK_SIZE);
}

void NTarParser::ReadPaxRecords(quint64 size)
{
    this->isPax = true;
    if(size > MAX_TEXT_SIZE)
    {
        ThrowDamaged();
    }
    const QByteArray data = this->input->ReadBytes(static_cast<size_t>(size));
    SkipToBlock();
    // Each record is "<size of the record> <key>=<value>\n".
    qsizetype pos = 0;
    std::optional<quint64> pieceOffset;
    while(pos < data.size() && data.at(pos) != '\0')
    {
        const qsizetype space = data.indexOf(' ', pos);
        const qsizetype equals = data.indexOf('=', pos);
        if(space < 0 || equals < space)
        {
            ThrowDamaged();
        }
        const quint64 recordSize = ToNumber(data.mid(pos, space - pos));
        const qsizetype next = pos + static_cast<qsizetype>(std::min<quint64>(recordSize, MAX_TEXT_SIZE));
        if(next > data.size() || next <= equals)
        {
            ThrowDamaged();
        }
        const QByteArray key = data.mid(space + 1, equals - space - 1);
        const QByteArray value = data.mid(equals + 1, next - equals - 2);
        // The oldest sparse format repeats these two keys.
        if(key == "GNU.sparse.offset")
        {
            pieceOffset = ToNumber(value);
        }
        else if(key == "GNU.sparse.numbytes" && pieceOffset)
        {
            AddPiece(*pieceOffset, ToNumber(value));
            pieceOffset.reset();
        }
        else
        {
            this->records.insert(key, value);
        }
        pos = next;
    }
}

void NTarParser::ReadEntry(NHeader& header)
{
    const auto findRecord = [this](const char* key)
    {
        const QByteArray value = this->records.value(key);
        return value;
    };
    const QByteArray paxSize = findRecord("size");
    const QByteArray paxName = findRecord("path");
    const QByteArray paxLinkName = findRecord("linkpath");
    const QByteArray paxTime = findRecord("mtime");
    const QByteArray sparseName = findRecord("GNU.sparse.name");
    if(!paxSize.isEmpty())
    {
        header.size = ToNumber(paxSize);
    }
    if(!paxTime.isEmpty())
    {
        header.modified = static_cast<qint64>(paxTime.toDouble());
    }

    NArchiveEntry entry;
    entry.modified = NTimeDecoder::FromUnix(header.modified);
    QByteArray name = this->longName.isEmpty() ? header.name : this->longName;
    name = paxName.isEmpty() ? name : paxName;
    name = sparseName.isEmpty() ? name : sparseName;
    entry.path = NNameDecoder::Decode(name);
    QByteArray linkName = this->longLinkName.isEmpty() ? header.linkName : this->longLinkName;
    linkName = paxLinkName.isEmpty() ? linkName : paxLinkName;

    quint64 dataSize = header.size;
    quint64 fileSize = header.size;
    bool isFile = false;
    switch(header.type)
    {
    case '\0':
    case '0':
    case '7':
        // Before ustar, a directory was a file whose name ends with a slash.
        entry.isDirectory = entry.path.endsWith(QLatin1Char('/'));
        isFile = !entry.isDirectory;
        break;
    case 'S':
        isFile = true;
        ReadGnuPieces(header, fileSize);
        break;
    case '1':
        entry.isHardLink = true;
        entry.linkTarget = NNameDecoder::Decode(linkName);
        // Only pax archives store data for hard links. In the others the size is just a copy.
        if(!this->isPax)
        {
            dataSize = 0;
        }
        isFile = dataSize > 0;
        break;
    case '2':
        entry.linkTarget = NNameDecoder::Decode(linkName);
        dataSize = 0;
        break;
    case '5':
        entry.isDirectory = true;
        dataSize = 0;
        break;
    case 'D':
        entry.isDirectory = true; // the data is a list of names
        break;
    case '3':
    case '4':
    case '6':
        return; // devices and pipes
    default:
        // Volume labels and other things that are not files
        this->input->Skip(dataSize);
        SkipToBlock();
        return;
    }

    if(!isFile)
    {
        this->reader->AddEntry(std::move(entry));
    }
    else
    {
        ReadPaxPieces(dataSize, fileSize);
        entry.isHardLink = false;
        entry.linkTarget.clear();
        entry.size = static_cast<qint64>(fileSize);
        entry.isExecutable = NUnixMode(header.mode & 0777).IsExecutable();
        NPackedFile file;
        file.offset = this->input->GetOffset();
        file.size = dataSize;
        file.pieces = this->pieces;
        CheckPieces(dataSize, fileSize);
        this->container.AddFile(*this->reader, std::move(entry), std::move(file));
    }
    this->input->Skip(dataSize);
    SkipToBlock();
}

void NTarParser::AddPiece(quint64 offset, quint64 size)
{
    if(this->pieces.size() >= MAX_PIECES)
    {
        ThrowDamaged();
    }
    this->pieces.push_back({ offset, size });
}

void NTarParser::CheckPieces(quint64 packedSize, quint64 fileSize) const
{
    if(this->pieces.empty() && packedSize != fileSize)
    {
        ThrowDamaged();
    }
    quint64 position = 0;
    quint64 leftSize = packedSize;
    for(const NSparsePiece& piece : this->pieces)
    {
        if(piece.offset < position || piece.offset > fileSize || piece.size > fileSize - piece.offset || piece.size > leftSize)
        {
            ThrowDamaged();
        }
        position = piece.offset + piece.size;
        leftSize -= piece.size;
    }
}

void NTarParser::ReadGnuPieces(const NHeader& header, quint64& fileSize)
{
    const auto readPieces = [this](const QByteArray& block, qsizetype pos, int count)
    {
        for(int index = 0; index < count; index++)
        {
            const quint64 offset = static_cast<quint64>(GetNumber(block, pos, SIZE_SIZE));
            const quint64 size = static_cast<quint64>(GetNumber(block, pos + SIZE_SIZE, SIZE_SIZE));
            if(block.at(pos) == '\0' && block.at(pos + SIZE_SIZE) == '\0')
            {
                break;
            }
            AddPiece(offset, size);
            pos += 2 * SIZE_SIZE;
        }
    };
    fileSize = static_cast<quint64>(GetNumber(header.block, GNU_REAL_SIZE_POS, SIZE_SIZE));
    readPieces(header.block, GNU_PIECES_POS, GNU_HEADER_PIECES);
    bool hasMore = header.block.at(GNU_MORE_POS) != '\0';
    while(hasMore)
    {
        const QByteArray block = this->input->ReadBytes(BLOCK_SIZE);
        readPieces(block, 0, GNU_BLOCK_PIECES);
        hasMore = block.at(GNU_BLOCK_MORE_POS) != '\0';
    }
    AddPiece(fileSize, 0); // so that a file without data also counts as sparse
}

void NTarParser::ReadPaxPieces(quint64& packedSize, quint64& fileSize)
{
    const QByteArray realSize = this->records.value("GNU.sparse.realsize", this->records.value("GNU.sparse.size"));
    if(realSize.isEmpty())
    {
        return;
    }
    fileSize = ToNumber(realSize);
    const QByteArray map = this->records.value("GNU.sparse.map");
    if(this->records.value("GNU.sparse.major") == "1")
    {
        // The map is at the start of the data: decimal numbers, each on its own line.
        const quint64 start = this->input->GetOffset();
        const auto readNumber = [this]
        {
            QByteArray digits;
            char letter = static_cast<char>(this->input->ReadU8());
            while(letter != '\n')
            {
                constexpr qsizetype MAX_DIGITS = 20;
                if(digits.size() >= MAX_DIGITS)
                {
                    ThrowDamaged();
                }
                digits += letter;
                letter = static_cast<char>(this->input->ReadU8());
            }
            const quint64 number = ToNumber(digits);
            return number;
        };
        while(!this->input->IsAtEnd() && *this->input->pos == '#')
        {
            while(this->input->ReadU8() != '\n')
            {
            }
        }
        const quint64 count = readNumber();
        for(quint64 index = 0; index < count; index++)
        {
            const quint64 offset = readNumber();
            const quint64 size = readNumber();
            AddPiece(offset, size);
        }
        SkipToBlock();
        const quint64 mapSize = this->input->GetOffset() - start;
        if(mapSize > packedSize)
        {
            ThrowDamaged();
        }
        packedSize -= mapSize;
    }
    else if(!map.isEmpty())
    {
        const QList<QByteArray> numbers = map.split(',');
        for(qsizetype index = 0; index + 1 < numbers.size(); index += 2)
        {
            AddPiece(ToNumber(numbers.at(index)), ToNumber(numbers.at(index + 1)));
        }
    }
    AddPiece(fileSize, 0);
}

}
