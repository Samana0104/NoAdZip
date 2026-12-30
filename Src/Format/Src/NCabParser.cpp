#include "NCabParser.h"

#include <QFileInfo>

#include "NNameDecoder.h"
#include "NTimeDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 HEADER_SIZE = 36;
constexpr size_t MAX_CABINETS = 1000;
constexpr size_t MAX_TEXT_SIZE = 256;

constexpr quint16 FLAG_PREVIOUS = 1;
constexpr quint16 FLAG_NEXT = 2;
constexpr quint16 FLAG_RESERVED = 4;

// Special folder numbers of files that are split between two cabinets
constexpr quint16 FROM_PREVIOUS = 0xFFFD;
constexpr quint16 TO_NEXT = 0xFFFE;
constexpr quint16 FROM_PREVIOUS_TO_NEXT = 0xFFFF;

constexpr quint16 ATTRIBUTE_UTF8 = 0x80;

}

NCabParser::NCabParser(NFileReaderPtr file, quint64 offset)
    : file(std::move(file))
    , offset(offset)
{
}

bool NCabParser::IsStart(const NFileReader& file, quint64 offset)
{
    constexpr qsizetype VERSION_POS = 24;
    const QByteArray start = file.Peek(offset, HEADER_SIZE);
    const bool isStart = start.size() == static_cast<qsizetype>(HEADER_SIZE) && start.startsWith("MSCF") && start.at(VERSION_POS + 1) == 1;
    return isStart;
}

NCabParser::NCabinet NCabParser::ReadCabinet(quint64 offset) const
{
    constexpr quint64 MAX_INTRO_SIZE = 128 * 1024; // names and reserved data
    NCabinet cabinet;
    cabinet.offset = offset;
    NByteParser parser(this->file->Peek(offset, HEADER_SIZE + MAX_INTRO_SIZE));
    if(!IsStart(*this->file, offset))
    {
        ThrowDamaged();
    }
    parser.Skip(16);
    cabinet.filesOffset = offset + parser.ReadLe32();
    parser.Skip(6);
    const quint16 folderCount = parser.ReadLe16();
    cabinet.fileCount = parser.ReadLe16();
    const quint16 flags = parser.ReadLe16();
    parser.Skip(4);
    quint8 folderReserved = 0;
    quint8 blockReserved = 0;
    if((flags & FLAG_RESERVED) != 0)
    {
        const quint16 headerReserved = parser.ReadLe16();
        folderReserved = parser.ReadU8();
        blockReserved = parser.ReadU8();
        parser.Skip(headerReserved);
    }
    if((flags & FLAG_PREVIOUS) != 0)
    {
        cabinet.previousName = NNameDecoder::Decode(parser.ReadCString());
        static_cast<void>(parser.ReadCString()); // name of the disk
    }
    if((flags & FLAG_NEXT) != 0)
    {
        cabinet.nextName = NNameDecoder::Decode(parser.ReadCString());
        static_cast<void>(parser.ReadCString());
    }

    NByteParser folderParser(this->file->ReadBlock(offset + parser.GetPos(), quint64{ folderCount } * (8U + folderReserved)));
    for(quint16 index = 0; index < folderCount; index++)
    {
        NCabFolder folder;
        NCabSegment segment;
        segment.offset = offset + folderParser.ReadLe32();
        segment.blockCount = folderParser.ReadLe16();
        segment.reservedSize = blockReserved;
        folder.method = folderParser.ReadLe16();
        folderParser.Skip(folderReserved);
        if(segment.blockCount > 0)
        {
            folder.segments.push_back(segment);
        }
        cabinet.folders.push_back(std::move(folder));
    }
    return cabinet;
}

std::optional<NCabParser::NCabinet> NCabParser::OpenOther(const QString& name)
{
    // Only the file name counts, so a hostile cabinet cannot point to another folder.
    const QString fileName = name.section(QLatin1Char('\\'), -1).section(QLatin1Char('/'), -1);
    const QString path = QFileInfo(this->file->GetPath()).path() + QLatin1Char('/') + fileName;
    std::optional<NCabinet> cabinet;
    if(!fileName.isEmpty() && QFileInfo(path).isFile())
    {
        const quint64 start = this->file->GetSize();
        this->file->AddPart(path);
        cabinet = ReadCabinet(start);
    }
    return cabinet;
}

NArchiveReaderPtr NCabParser::Parse()
{
    std::deque<NCabinet> cabinets;
    cabinets.push_back(ReadCabinet(this->offset));
    bool isPreviousMissing = false;
    while(!cabinets.front().previousName.isEmpty() && cabinets.size() < MAX_CABINETS && !isPreviousMissing)
    {
        std::optional<NCabinet> previous = OpenOther(cabinets.front().previousName);
        isPreviousMissing = !previous;
        if(previous)
        {
            cabinets.push_front(std::move(*previous));
        }
    }
    bool isNextMissing = false;
    while(!cabinets.back().nextName.isEmpty() && cabinets.size() < MAX_CABINETS && !isNextMissing)
    {
        std::optional<NCabinet> next = OpenOther(cabinets.back().nextName);
        isNextMissing = !next;
        if(next)
        {
            cabinets.push_back(std::move(*next));
        }
    }
    for(size_t index = 0; index < cabinets.size(); index++)
    {
        AddCabinet(std::move(cabinets[index]), index == 0);
    }
    if(isNextMissing && !this->folders.empty())
    {
        this->folders.back().isIncomplete = true;
    }

    // Sort the files by folder and position, so that each folder is read once.
    std::ranges::stable_sort(this->files, [](const NCabFile& left, const NCabFile& right)
                             {
                                 return std::pair(left.folder, left.offset) < std::pair(right.folder, right.offset);
                             });
    for(const NCabFile& cabFile : this->files)
    {
        NCabFolder& folder = this->folders[cabFile.folder];
        folder.size = std::max(folder.size, cabFile.offset + cabFile.size);
    }
    auto reader = std::make_unique<NPackedReader>();
    std::optional<size_t> openFolder;
    quint64 position = 0;
    for(NCabFile& cabFile : this->files)
    {
        // Damaged cabinets can have files that overlap.
        if(openFolder != cabFile.folder || cabFile.offset < position)
        {
            openFolder = cabFile.folder;
            const auto folder = std::make_shared<const NCabFolder>(this->folders[cabFile.folder]);
            reader->AddStream([archive = this->file, folder]
                              {
                                  NSourcePtr source = NCabFolder::Open(archive, folder);
                                  return source;
                              });
        }
        position = cabFile.offset + cabFile.size;
        reader->AddFile(std::move(cabFile.entry), NPackedFile{ cabFile.offset, cabFile.size, std::nullopt, {}, {} });
    }
    return reader;
}

void NCabParser::AddCabinet(NCabinet cabinet, bool isFirst)
{
    // Find out if the first folder continues the last folder of the previous cabinet.
    size_t firstFolder = this->folders.size();
    bool isContinued = false;
    if(cabinet.fileCount > 0)
    {
        constexpr quint64 FOLDER_FIELD = 8;
        NByteParser parser(this->file->ReadBlock(cabinet.filesOffset + FOLDER_FIELD, sizeof(quint16)));
        const quint16 folder = parser.ReadLe16();
        isContinued = folder == FROM_PREVIOUS || folder == FROM_PREVIOUS_TO_NEXT;
    }
    if(isContinued && !cabinet.folders.empty())
    {
        if(isFirst)
        {
            cabinet.folders.front().segments.clear(); // cannot be read without its start
            cabinet.folders.front().isIncomplete = true;
        }
        else if(!this->folders.empty())
        {
            firstFolder--;
            NCabFolder& last = this->folders.back();
            const std::vector<NCabSegment>& segments = cabinet.folders.front().segments;
            last.segments.insert(last.segments.end(), segments.begin(), segments.end());
            cabinet.folders.erase(cabinet.folders.begin());
        }
    }
    this->folders.insert(this->folders.end(), cabinet.folders.begin(), cabinet.folders.end());
    ReadFiles(cabinet, firstFolder, isContinued && !isFirst);
}

void NCabParser::ReadFiles(const NCabinet& cabinet, size_t firstFolder, bool isContinued)
{
    constexpr quint64 FILE_HEADER_SIZE = 16;
    constexpr size_t READ_SIZE = 64 * 1024;
    quint64 position = cabinet.filesOffset;
    QByteArray data;
    qsizetype pos = 0;
    for(quint32 index = 0; index < cabinet.fileCount; index++)
    {
        if(data.size() - pos < static_cast<qsizetype>(FILE_HEADER_SIZE + MAX_TEXT_SIZE + 1))
        {
            position += static_cast<quint64>(pos);
            data = this->file->Peek(position, READ_SIZE);
            pos = 0;
        }
        NByteParser parser(data);
        parser.Seek(static_cast<quint64>(pos));
        NCabFile cabFile;
        cabFile.size = parser.ReadLe32();
        cabFile.offset = parser.ReadLe32();
        const quint16 folder = parser.ReadLe16();
        const quint32 date = parser.ReadLe16();
        const quint32 time = parser.ReadLe16();
        const quint16 attributes = parser.ReadLe16();
        const QByteArray name = parser.ReadCString();
        pos = static_cast<qsizetype>(parser.GetPos());

        const bool isFromPrevious = folder == FROM_PREVIOUS || folder == FROM_PREVIOUS_TO_NEXT;
        if(isFromPrevious && isContinued)
        {
            continue; // the previous cabinet has the same entry
        }
        cabFile.folder = firstFolder + folder;
        if(isFromPrevious)
        {
            cabFile.folder = firstFolder;
        }
        else if(folder == TO_NEXT)
        {
            cabFile.folder = this->folders.size() - 1;
        }
        if(cabFile.folder >= this->folders.size())
        {
            ThrowDamaged();
        }
        cabFile.entry.path = (attributes & ATTRIBUTE_UTF8) != 0 ? QString::fromUtf8(name) : NNameDecoder::Decode(name);
        cabFile.entry.path.replace(QLatin1Char('\\'), QLatin1Char('/'));
        cabFile.entry.size = static_cast<qint64>(cabFile.size);
        cabFile.entry.modified = NTimeDecoder::FromDos((date << 16) | time);
        this->files.push_back(std::move(cabFile));
    }
}

}
