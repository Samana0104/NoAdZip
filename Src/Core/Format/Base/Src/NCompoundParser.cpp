#include "NCompoundParser.h"

#include <QtEndian>

#include "NByteParser.h"
#include "NNameDecoder.h"
#include "NTimeDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 HEADER_SIZE = 512;
constexpr quint32 MAX_SECTOR = 0xFFFFFFFA; // higher numbers have a special meaning
constexpr quint32 NO_NODE = 0xFFFFFFFF;
constexpr int MAX_DEPTH = 256;

QByteArray GetMagic()
{
    return QByteArray("\xD0\xCF\x11\xE0\xA1\xB1\x1A\xE1", 8);
}

void AppendNumbers(std::vector<quint32>& numbers, const QByteArray& data)
{
    for(qsizetype pos = 0; pos + static_cast<qsizetype>(sizeof(quint32)) <= data.size(); pos += sizeof(quint32))
    {
        numbers.push_back(qFromLittleEndian<quint32>(data.constData() + pos));
    }
}

// Installers pack two letters of a stream name in one character. This makes the names readable.
QString DecodeName(const QString& name)
{
    constexpr char16_t PAIR_START = 0x3800;
    constexpr char16_t SINGLE_START = 0x4800;
    constexpr char16_t TABLE_MARK = 0x4840;
    constexpr char16_t FIRST_PRINTABLE = 0x20;
    const QString letters = QStringLiteral("0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz._");
    QString text;
    for(const QChar character : name)
    {
        const char16_t code = character.unicode();
        if(code >= PAIR_START && code < SINGLE_START)
        {
            text += letters.at((code - PAIR_START) & 0x3F);
            text += letters.at((code - PAIR_START) >> 6);
        }
        else if(code >= SINGLE_START && code < TABLE_MARK)
        {
            text += letters.at(code - SINGLE_START);
        }
        else if(code == TABLE_MARK)
        {
            text += QLatin1Char('!');
        }
        else if(code < FIRST_PRINTABLE)
        {
            text += QStringLiteral("[%1]").arg(static_cast<uint>(code));
        }
        else
        {
            text += character == QLatin1Char('/') ? QLatin1Char('_') : character;
        }
    }
    return text;
}

}

NCompoundParser::NCompoundParser(NFileReaderPtr file)
    : file(std::move(file))
    , reader(std::make_unique<NPackedReader>())
{
}

bool NCompoundParser::IsMatch(const NFileReader& file)
{
    const bool isMatch = file.GetSize() >= HEADER_SIZE && file.Peek(0, static_cast<size_t>(GetMagic().size())) == GetMagic();
    return isMatch;
}

void NCompoundParser::ReadHeader()
{
    constexpr quint64 SECTOR_SHIFT_OFFSET = 0x1E;
    constexpr quint64 DIRECTORY_OFFSET = 0x30;
    constexpr quint16 MAX_SECTOR_SHIFT = 20;
    constexpr qsizetype FIRST_TABLE_COUNT = 109;
    NByteParser header(this->file->ReadBlock(0, HEADER_SIZE));
    header.Seek(SECTOR_SHIFT_OFFSET);
    const quint16 sectorShift = header.ReadLe16();
    const quint16 smallShift = header.ReadLe16();
    if(sectorShift < 7 || sectorShift > MAX_SECTOR_SHIFT || smallShift < 2 || smallShift > sectorShift)
    {
        ThrowDamaged();
    }
    this->sectorSize = 1ULL << sectorShift;
    this->smallSectorSize = 1ULL << smallShift;
    header.Seek(DIRECTORY_OFFSET);
    this->directorySector = header.ReadLe32();
    header.Skip(sizeof(quint32));
    this->maxSmallSize = header.ReadLe32();
    this->smallTableSector = header.ReadLe32();
    header.Skip(sizeof(quint32));
    quint32 listSector = header.ReadLe32();
    header.Skip(sizeof(quint32));

    // The sector table is in sectors that are listed in the header, and in a chain of sectors for large files.
    std::vector<quint32> tableSectors;
    AppendNumbers(tableSectors, header.ReadBytes(FIRST_TABLE_COUNT * sizeof(quint32)));
    const quint64 maxSectors = this->file->GetSize() / this->sectorSize;
    quint64 listCount = 0;
    while(listSector < MAX_SECTOR)
    {
        AppendNumbers(tableSectors, this->file->ReadBlock((listSector + quint64{ 1 }) * this->sectorSize, this->sectorSize));
        listSector = tableSectors.back();
        tableSectors.pop_back();
        listCount++;
        if(listCount > maxSectors)
        {
            ThrowDamaged();
        }
    }
    std::erase_if(tableSectors, [](quint32 sector)
                  {
                      return sector >= MAX_SECTOR;
                  });
    if(tableSectors.size() > maxSectors)
    {
        ThrowDamaged();
    }
    for(const quint32 sector : tableSectors)
    {
        AppendNumbers(this->sectorTable, this->file->ReadBlock((sector + quint64{ 1 }) * this->sectorSize, this->sectorSize));
    }
}

NCompoundParser::NExtents NCompoundParser::FollowChain(const std::vector<quint32>& table, quint32 firstSector, quint64 size, quint64 sectorSize, const std::function<quint64(quint32)>& getOffset)
{
    NExtents extents;
    quint32 sector = firstSector;
    quint64 left = size;
    size_t count = 0;
    while(left > 0)
    {
        if(sector >= table.size() || count > table.size())
        {
            ThrowDamaged();
        }
        const quint64 offset = getOffset(sector);
        const quint64 partSize = std::min(left, sectorSize);
        if(!extents.empty() && extents.back().offset + extents.back().size == offset)
        {
            extents.back().size += partSize;
        }
        else
        {
            extents.push_back({ offset, partSize });
        }
        left -= partSize;
        sector = table[sector];
        count++;
    }
    return extents;
}

QByteArray NCompoundParser::ReadChain(quint32 firstSector) const
{
    QByteArray data;
    quint32 sector = firstSector;
    size_t count = 0;
    while(sector < MAX_SECTOR)
    {
        if(sector >= this->sectorTable.size() || count > this->sectorTable.size())
        {
            ThrowDamaged();
        }
        data += this->file->ReadBlock((sector + quint64{ 1 }) * this->sectorSize, this->sectorSize);
        sector = this->sectorTable[sector];
        count++;
    }
    return data;
}

void NCompoundParser::ReadNodes()
{
    constexpr quint64 NODE_SIZE = 128;
    constexpr quint64 NAME_SIZE = 64;
    constexpr quint64 MODIFIED_OFFSET = 0x6C;
    constexpr quint64 SMALL_VERSION_SECTOR = 512; // files with such sectors have sizes of 32 bits
    const QByteArray data = ReadChain(this->directorySector);
    for(quint64 offset = 0; offset + NODE_SIZE <= static_cast<quint64>(data.size()); offset += NODE_SIZE)
    {
        NByteParser parser(data.sliced(static_cast<qsizetype>(offset), NODE_SIZE));
        const QByteArray name = parser.ReadBytes(NAME_SIZE);
        const quint16 nameSize = parser.ReadLe16(); // with the zero at the end
        NNode node;
        node.name = DecodeName(NNameDecoder::DecodeUtf16(name.first(std::clamp<qsizetype>(nameSize - 2, 0, NAME_SIZE))));
        node.kind = static_cast<NNodeKind>(parser.ReadU8());
        parser.Skip(1);
        node.left = parser.ReadLe32();
        node.right = parser.ReadLe32();
        node.child = parser.ReadLe32();
        parser.Seek(MODIFIED_OFFSET);
        node.modified = parser.ReadLe64();
        node.firstSector = parser.ReadLe32();
        node.size = this->sectorSize == SMALL_VERSION_SECTOR ? parser.ReadLe32() : parser.ReadLe64();
        this->nodes.push_back(std::move(node));
    }
    this->isVisited.resize(this->nodes.size());
    if(this->nodes.empty() || this->nodes.front().kind != NNodeKind::ROOT)
    {
        ThrowDamaged();
    }

    AppendNumbers(this->smallSectorTable, ReadChain(this->smallTableSector));
    // All small sectors are together in the stream of the root.
    quint32 sector = this->nodes.front().firstSector;
    while(sector < MAX_SECTOR && this->smallSectorParts.size() * this->sectorSize < this->nodes.front().size)
    {
        if(sector >= this->sectorTable.size())
        {
            ThrowDamaged();
        }
        this->smallSectorParts.push_back((sector + quint64{ 1 }) * this->sectorSize);
        sector = this->sectorTable[sector];
    }
}

NCompoundParser::NExtents NCompoundParser::GetExtents(const NNode& node) const
{
    NExtents extents;
    if(node.size >= this->maxSmallSize)
    {
        extents = FollowChain(this->sectorTable, node.firstSector, node.size, this->sectorSize, [this](quint32 sector)
                              {
                                  return (sector + quint64{ 1 }) * this->sectorSize;
                              });
    }
    else
    {
        extents = FollowChain(this->smallSectorTable, node.firstSector, node.size, this->smallSectorSize, [this](quint32 sector)
                              {
                                  const quint64 offset = sector * this->smallSectorSize;
                                  const quint64 part = offset / this->sectorSize;
                                  if(part >= this->smallSectorParts.size())
                                  {
                                      ThrowDamaged();
                                  }
                                  return this->smallSectorParts[part] + offset % this->sectorSize;
                              });
    }
    return extents;
}

void NCompoundParser::AddTree(quint32 firstNode, const QString& prefix, int depth)
{
    if(depth > MAX_DEPTH)
    {
        ThrowDamaged();
    }
    // The tree can be as deep as it has nodes, so it is not read by recursion.
    std::vector<quint32> waiting;
    quint32 current = firstNode;
    while(current != NO_NODE || !waiting.empty())
    {
        while(current != NO_NODE)
        {
            if(current >= this->nodes.size() || this->isVisited[current])
            {
                ThrowDamaged();
            }
            this->isVisited[current] = true;
            waiting.push_back(current);
            current = this->nodes[current].left;
        }
        const NNode& node = this->nodes[waiting.back()];
        waiting.pop_back();
        AddNode(node, prefix, depth);
        current = node.right;
    }
}

void NCompoundParser::AddNode(const NNode& node, const QString& prefix, int depth)
{
    NArchiveEntry entry;
    entry.path = prefix + node.name;
    entry.modified = NTimeDecoder::FromFileTime(node.modified);
    if(node.kind == NNodeKind::FOLDER)
    {
        entry.isDirectory = true;
        this->reader->AddEntry(std::move(entry));
        AddTree(node.child, prefix + node.name + QLatin1Char('/'), depth + 1);
    }
    else if(node.kind == NNodeKind::STREAM)
    {
        entry.size = static_cast<qint64>(node.size);
        if(node.size == 0)
        {
            this->reader->AddEntry(std::move(entry));
            return;
        }
        NExtents extents;
        try
        {
            extents = GetExtents(node);
        }
        catch(const NArchiveError& error)
        {
            this->reader->SetListError(error); // The other streams can still be good.
            return;
        }
        this->streams.insert(entry.path, std::make_shared<NFileReader>(this->file, extents));
        this->reader->AddFile(std::move(entry), node.size, std::nullopt, [file = this->file, extents]
                              {
                                  NSourcePtr source = std::make_unique<NFileSource>(file, extents);
                                  return source;
                              });
    }
}

QHash<QString, std::vector<NExtent>> NCompoundParser::FindStreams()
{
    ReadHeader();
    ReadNodes();
    QHash<QString, std::vector<NExtent>> streams;
    for(const NNode& node : this->nodes)
    {
        if(node.kind != NNodeKind::STREAM)
        {
            continue;
        }
        try
        {
            streams.insert(node.name, GetExtents(node));
        }
        catch(const NArchiveError&)
        {
            continue; // Only the reader of the tables knows whether this stream matters.
        }
    }
    return streams;
}

const NCompoundStreams& NCompoundParser::GetStreams() const
{
    return this->streams;
}

NArchiveReaderPtr NCompoundParser::Parse()
{
    ReadHeader();
    ReadNodes();
    AddTree(this->nodes.front().child, QString(), 0);
    return std::move(this->reader);
}

}
