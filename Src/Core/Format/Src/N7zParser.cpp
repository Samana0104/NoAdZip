#include "N7zParser.h"

#include "NCrc32.h"
#include "NFuzzMode.h"
#include "NInputBuffer.h"
#include "NTimeDecoder.h"
#include "NUnixMode.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 ID_END = 0x00;
constexpr quint64 ID_HEADER = 0x01;
constexpr quint64 ID_ARCHIVE_PROPERTIES = 0x02;
constexpr quint64 ID_ADDITIONAL_STREAMS = 0x03;
constexpr quint64 ID_MAIN_STREAMS = 0x04;
constexpr quint64 ID_FILES = 0x05;
constexpr quint64 ID_PACK_INFO = 0x06;
constexpr quint64 ID_UNPACK_INFO = 0x07;
constexpr quint64 ID_SUB_STREAMS = 0x08;
constexpr quint64 ID_SIZE = 0x09;
constexpr quint64 ID_CRC = 0x0A;
constexpr quint64 ID_FOLDER = 0x0B;
constexpr quint64 ID_CODER_SIZES = 0x0C;
constexpr quint64 ID_FILE_COUNTS = 0x0D;
constexpr quint64 ID_EMPTY_STREAM = 0x0E;
constexpr quint64 ID_EMPTY_FILE = 0x0F;
constexpr quint64 ID_ANTI = 0x10;
constexpr quint64 ID_NAMES = 0x11;
constexpr quint64 ID_MODIFIED = 0x14;
constexpr quint64 ID_ATTRIBUTES = 0x15;
constexpr quint64 ID_PACKED_HEADER = 0x17;

constexpr size_t MAX_CODERS = 32;
constexpr quint64 MAX_HEADER_SIZE = 512ULL * 1024 * 1024;

constexpr quint32 ATTRIBUTE_DIRECTORY = 0x10;
constexpr quint32 ATTRIBUTE_UNIX = 0x8000; // the high 16 bits hold the Unix mode

quint32 GetCrc(const QByteArray& data)
{
    const quint32 crc = NCrc32::Update(0, reinterpret_cast<const quint8*>(data.constData()), static_cast<size_t>(data.size()));
    return crc;
}

void Expect(quint64 id, quint64 expected)
{
    if(id != expected)
    {
        ThrowDamaged();
    }
}

}

N7zParser::N7zParser(NFileReaderPtr file, quint64 offset)
    : file(std::move(file))
    , offset(offset)
{
}

bool N7zParser::IsStart(const NFileReader& file, quint64 offset)
{
    const QByteArray start = file.Peek(offset, START_HEADER_SIZE);
    if(start.size() < static_cast<qsizetype>(START_HEADER_SIZE) || !start.startsWith("7z\xBC\xAF\x27\x1C"))
    {
        return false;
    }
    constexpr quint64 CRC_POS = 8;
    NByteParser parser(start);
    parser.Seek(CRC_POS);
    return parser.ReadLe32() == GetCrc(start.mid(static_cast<qsizetype>(parser.GetPos()))) || IS_FUZZING;
}

quint64 N7zParser::ReadNumber(NByteParser& parser)
{
    const quint8 first = parser.ReadU8();
    quint64 value = 0;
    quint8 mask = 0x80;
    unsigned shift = 0;
    while(mask != 0 && (first & mask) != 0)
    {
        value |= static_cast<quint64>(parser.ReadU8()) << shift;
        shift += 8;
        mask >>= 1;
    }
    if(mask != 0)
    {
        value |= static_cast<quint64>(first & (mask - 1)) << shift;
    }
    return value;
}

size_t N7zParser::ReadCount(NByteParser& parser)
{
    constexpr quint64 BITS_PER_BYTE = 8;
    const quint64 count = ReadNumber(parser);
    if(count > (parser.GetLeft() + 1) * BITS_PER_BYTE)
    {
        ThrowDamaged();
    }
    return static_cast<size_t>(count);
}

std::vector<bool> N7zParser::ReadBits(NByteParser& parser, size_t count)
{
    std::vector<bool> bits(count);
    quint8 byte = 0;
    for(size_t index = 0; index < count; index++)
    {
        if(index % 8 == 0)
        {
            byte = parser.ReadU8();
        }
        bits[index] = (byte & (0x80 >> (index % 8))) != 0;
    }
    return bits;
}

std::vector<bool> N7zParser::ReadOptionalBits(NByteParser& parser, size_t count)
{
    const bool isAllSet = parser.ReadU8() != 0;
    std::vector<bool> bits = isAllSet ? std::vector<bool>(count, true) : ReadBits(parser, count);
    return bits;
}

std::vector<std::optional<quint32>> N7zParser::ReadCrcs(NByteParser& parser, size_t count)
{
    const std::vector<bool> isDefined = ReadOptionalBits(parser, count);
    std::vector<std::optional<quint32>> crcs(count);
    for(size_t index = 0; index < count; index++)
    {
        if(isDefined[index])
        {
            crcs[index] = parser.ReadLe32();
        }
    }
    return crcs;
}

QByteArray N7zParser::ReadHeader()
{
    NByteParser start(this->file->ReadBlock(this->offset, START_HEADER_SIZE));
    start.Skip(12);
    const quint64 headerOffset = start.ReadLe64();
    const quint64 headerSize = start.ReadLe64();
    const quint32 headerCrc = start.ReadLe32();
    this->offset += START_HEADER_SIZE;
    QByteArray header;
    if(headerSize == 0)
    {
        return header;
    }
    if(headerOffset > this->file->GetSize())
    {
        ThrowDamaged();
    }
    header = this->file->ReadBlock(this->offset + headerOffset, headerSize);
    if(GetCrc(header) != headerCrc && !IS_FUZZING)
    {
        ThrowDamaged();
    }

    // The header itself can be packed, even several times.
    while(static_cast<quint8>(header.at(0)) == ID_PACKED_HEADER)
    {
        NByteParser parser(header);
        parser.Skip(1);
        const NStreamInfo info = ReadStreamInfo(parser);
        if(info.folders.size() != 1 || info.folders.front().GetSize() > MAX_HEADER_SIZE)
        {
            ThrowDamaged();
        }
        header = ReadPackedHeader(info.folders.front());
    }
    return header;
}

QByteArray N7zParser::ReadPackedHeader(const N7zFolder& folder) const
{
    QByteArray header;
    try
    {
        const NInputPtr input = MakeInput(folder.Open(this->file, this->keys));
        header = input->ReadBytes(static_cast<size_t>(folder.GetSize()));
        if(header.isEmpty() || (folder.crc && GetCrc(header) != *folder.crc && !IS_FUZZING))
        {
            ThrowDamaged();
        }
    }
    catch(const NArchiveError& error)
    {
        if(folder.IsEncrypted() && error.GetKind() == NArchiveErrorKind::DAMAGED)
        {
            throw NArchiveError(NArchiveErrorKind::WRONG_PASSWORD);
        }
        throw;
    }
    return header;
}

NArchiveReaderPtr N7zParser::Parse()
{
    auto reader = std::make_unique<NPackedReader>();
    const QByteArray header = ReadHeader();
    if(header.isEmpty())
    {
        return reader;
    }

    NByteParser parser(header);
    Expect(ReadNumber(parser), ID_HEADER);
    NStreamInfo info;
    std::vector<NFileInfo> files;
    quint64 id = ReadNumber(parser);
    while(id != ID_END)
    {
        switch(id)
        {
        case ID_ARCHIVE_PROPERTIES:
            while(ReadNumber(parser) != ID_END)
            {
                parser.Skip(ReadNumber(parser));
            }
            break;
        case ID_ADDITIONAL_STREAMS:
            static_cast<void>(ReadStreamInfo(parser));
            break;
        case ID_MAIN_STREAMS:
            info = ReadStreamInfo(parser);
            break;
        case ID_FILES:
            files = ReadFiles(parser);
            break;
        default:
            ThrowDamaged();
        }
        id = ReadNumber(parser);
    }
    AddFiles(info, files, *reader);
    return reader;
}

N7zParser::NStreamInfo N7zParser::ReadStreamInfo(NByteParser& parser) const
{
    NStreamInfo info;
    std::vector<N7zPackedStream> streams;
    bool hasSubStreams = false;
    quint64 id = ReadNumber(parser);
    while(id != ID_END)
    {
        switch(id)
        {
        case ID_PACK_INFO:
            streams = ReadPackInfo(parser);
            break;
        case ID_UNPACK_INFO:
            ReadFolders(parser, std::move(streams), info);
            streams.clear();
            break;
        case ID_SUB_STREAMS:
            ReadSubStreams(parser, info);
            hasSubStreams = true;
            break;
        default:
            ThrowDamaged();
        }
        id = ReadNumber(parser);
    }
    if(!hasSubStreams)
    {
        info.fileCounts.assign(info.folders.size(), 1);
        for(const N7zFolder& folder : info.folders)
        {
            info.fileSizes.push_back(folder.GetSize());
            info.crcs.push_back(folder.crc);
        }
    }
    return info;
}

std::vector<N7zPackedStream> N7zParser::ReadPackInfo(NByteParser& parser) const
{
    quint64 streamOffset = this->offset + ReadNumber(parser);
    std::vector<N7zPackedStream> streams(ReadCount(parser));
    quint64 id = ReadNumber(parser);
    while(id != ID_END)
    {
        switch(id)
        {
        case ID_SIZE:
            for(N7zPackedStream& stream : streams)
            {
                stream.offset = streamOffset;
                stream.size = ReadNumber(parser);
                streamOffset += stream.size;
            }
            break;
        case ID_CRC:
            static_cast<void>(ReadCrcs(parser, streams.size()));
            break;
        default:
            ThrowDamaged();
        }
        id = ReadNumber(parser);
    }
    return streams;
}

void N7zParser::ReadFolders(NByteParser& parser, std::vector<N7zPackedStream> streams, NStreamInfo& info)
{
    Expect(ReadNumber(parser), ID_FOLDER);
    const size_t folderCount = ReadCount(parser);
    if(parser.ReadU8() != 0)
    {
        ThrowUnsupported(QStringLiteral("7z external"));
    }
    size_t usedStreams = 0;
    for(size_t index = 0; index < folderCount; index++)
    {
        N7zFolder folder = ReadFolder(parser);
        const size_t count = folder.packedStreams.size();
        if(count > streams.size() - usedStreams)
        {
            ThrowDamaged();
        }
        std::copy_n(streams.begin() + static_cast<ptrdiff_t>(usedStreams), count, folder.packedStreams.begin());
        usedStreams += count;
        info.folders.push_back(std::move(folder));
    }

    Expect(ReadNumber(parser), ID_CODER_SIZES);
    for(N7zFolder& folder : info.folders)
    {
        for(N7zCoder& coder : folder.coders)
        {
            coder.size = ReadNumber(parser);
        }
    }
    quint64 id = ReadNumber(parser);
    while(id != ID_END)
    {
        Expect(id, ID_CRC);
        const std::vector<std::optional<quint32>> crcs = ReadCrcs(parser, folderCount);
        for(size_t index = 0; index < folderCount; index++)
        {
            info.folders[index].crc = crcs[index];
        }
        id = ReadNumber(parser);
    }
}

N7zFolder N7zParser::ReadFolder(NByteParser& parser)
{
    constexpr quint8 ID_SIZE_MASK = 0x0F;
    constexpr quint8 FLAG_COMPLEX = 0x10;
    constexpr quint8 FLAG_PROPS = 0x20;
    constexpr quint8 FLAG_RESERVED = 0xC0;

    N7zFolder folder;
    const quint64 coderCount = ReadNumber(parser);
    if(coderCount == 0 || coderCount > MAX_CODERS)
    {
        ThrowDamaged();
    }
    size_t inputCount = 0;
    for(quint64 index = 0; index < coderCount; index++)
    {
        N7zCoder coder;
        const quint8 flags = parser.ReadU8();
        const quint8 idSize = flags & ID_SIZE_MASK;
        if((flags & FLAG_RESERVED) != 0 || idSize > sizeof(quint64))
        {
            ThrowUnsupported(QStringLiteral("7z"));
        }
        for(quint8 byte = 0; byte < idSize; byte++)
        {
            coder.method = (coder.method << 8) | parser.ReadU8();
        }
        if((flags & FLAG_COMPLEX) != 0)
        {
            const quint64 inputs = ReadNumber(parser);
            if(inputs == 0 || inputs > MAX_CODERS || ReadNumber(parser) != 1)
            {
                ThrowUnsupported(QStringLiteral("7z %1").arg(coder.method, 0, 16));
            }
            coder.inputCount = static_cast<quint32>(inputs);
        }
        if((flags & FLAG_PROPS) != 0)
        {
            coder.props = parser.ReadBytes(ReadNumber(parser));
        }
        coder.firstInput = static_cast<quint32>(inputCount);
        inputCount += coder.inputCount;
        folder.coders.push_back(std::move(coder));
    }

    // Every coder but one gives its data to an input of another coder.
    folder.inputCoders.resize(inputCount);
    folder.inputStreams.resize(inputCount);
    std::vector<bool> isUsed(folder.coders.size());
    const size_t pairCount = folder.coders.size() - 1;
    for(size_t index = 0; index < pairCount; index++)
    {
        const quint64 input = ReadNumber(parser);
        const quint64 coder = ReadNumber(parser);
        if(input >= inputCount || coder >= folder.coders.size() || folder.inputCoders[input] || isUsed[coder])
        {
            ThrowDamaged();
        }
        folder.inputCoders[input] = coder;
        isUsed[coder] = true;
    }
    folder.mainCoder = static_cast<size_t>(std::ranges::find(isUsed, false) - isUsed.begin());

    if(inputCount < pairCount + 1)
    {
        ThrowDamaged();
    }
    const size_t streamCount = inputCount - pairCount;
    folder.packedStreams.resize(streamCount);
    if(streamCount == 1)
    {
        const auto input = std::ranges::find_if(folder.inputCoders, [](const std::optional<size_t>& coder)
                                                {
                                                    return !coder.has_value();
                                                });
        folder.inputStreams[static_cast<size_t>(input - folder.inputCoders.begin())] = 0;
    }
    else
    {
        std::vector<bool> hasStream(inputCount);
        for(size_t stream = 0; stream < streamCount; stream++)
        {
            const quint64 input = ReadNumber(parser);
            if(input >= inputCount || folder.inputCoders[input] || hasStream[input])
            {
                ThrowDamaged();
            }
            folder.inputStreams[input] = stream;
            hasStream[input] = true;
        }
    }
    folder.Check();
    return folder;
}

void N7zParser::ReadSubStreams(NByteParser& parser, NStreamInfo& info)
{
    info.fileCounts.assign(info.folders.size(), 1);
    quint64 id = ReadNumber(parser);
    if(id == ID_FILE_COUNTS)
    {
        for(size_t& count : info.fileCounts)
        {
            count = ReadCount(parser);
        }
        id = ReadNumber(parser);
    }

    // The size of the last file in a folder is what is left.
    const bool hasSizes = id == ID_SIZE;
    for(size_t index = 0; index < info.folders.size(); index++)
    {
        quint64 left = info.folders[index].GetSize();
        for(size_t file = 0; file + 1 < info.fileCounts[index]; file++)
        {
            if(!hasSizes)
            {
                ThrowDamaged();
            }
            const quint64 size = ReadNumber(parser);
            if(size > left)
            {
                ThrowDamaged();
            }
            left -= size;
            info.fileSizes.push_back(size);
        }
        if(info.fileCounts[index] > 0)
        {
            info.fileSizes.push_back(left);
        }
    }
    if(hasSizes)
    {
        id = ReadNumber(parser);
    }

    // The checksum of a folder with a single file is not repeated.
    std::vector<size_t> unknownCrcs;
    for(size_t index = 0; index < info.folders.size(); index++)
    {
        const bool isKnown = info.fileCounts[index] == 1 && info.folders[index].crc;
        for(size_t file = 0; file < info.fileCounts[index]; file++)
        {
            if(!isKnown)
            {
                unknownCrcs.push_back(info.crcs.size());
            }
            info.crcs.push_back(isKnown ? info.folders[index].crc : std::nullopt);
        }
    }
    while(id != ID_END)
    {
        Expect(id, ID_CRC);
        const std::vector<std::optional<quint32>> crcs = ReadCrcs(parser, unknownCrcs.size());
        for(size_t index = 0; index < crcs.size(); index++)
        {
            info.crcs[unknownCrcs[index]] = crcs[index];
        }
        id = ReadNumber(parser);
    }
}

std::vector<N7zParser::NFileInfo> N7zParser::ReadFiles(NByteParser& parser)
{
    std::vector<NFileInfo> files(ReadCount(parser));
    std::vector<size_t> withoutData;
    quint64 id = ReadNumber(parser);
    while(id != ID_END)
    {
        NByteParser field(parser.ReadBytes(ReadNumber(parser)));
        const auto checkExternal = [&field]
        {
            if(field.ReadU8() != 0)
            {
                ThrowUnsupported(QStringLiteral("7z external"));
            }
        };
        switch(id)
        {
        case ID_EMPTY_STREAM:
        {
            const std::vector<bool> bits = ReadBits(field, files.size());
            for(size_t index = 0; index < files.size(); index++)
            {
                files[index].hasData = !bits[index];
                if(bits[index])
                {
                    withoutData.push_back(index);
                }
            }
            break;
        }
        case ID_EMPTY_FILE:
        case ID_ANTI:
        {
            const std::vector<bool> bits = ReadBits(field, withoutData.size());
            for(size_t index = 0; index < bits.size(); index++)
            {
                NFileInfo& file = files[withoutData[index]];
                (id == ID_ANTI ? file.isAnti : file.isEmptyFile) = bits[index];
            }
            break;
        }
        case ID_NAMES:
        {
            checkExternal();
            for(NFileInfo& file : files)
            {
                char16_t letter = field.ReadLe16();
                while(letter != u'\0')
                {
                    file.path += QChar(letter);
                    letter = field.ReadLe16();
                }
            }
            break;
        }
        case ID_MODIFIED:
        case ID_ATTRIBUTES:
        {
            const std::vector<bool> isDefined = ReadOptionalBits(field, files.size());
            checkExternal();
            for(size_t index = 0; index < files.size(); index++)
            {
                if(isDefined[index] && id == ID_MODIFIED)
                {
                    files[index].modified = field.ReadLe64();
                }
                else if(isDefined[index])
                {
                    files[index].attributes = field.ReadLe32();
                }
            }
            break;
        }
        default:
            break; // other times, padding
        }
        id = ReadNumber(parser);
    }
    return files;
}

void N7zParser::AddFiles(const NStreamInfo& info, const std::vector<NFileInfo>& files, NPackedReader& reader) const
{
    size_t folder = 0;
    size_t stream = 0;     // among all files with data
    size_t folderFile = 0; // of the current folder
    quint64 position = 0;
    for(const NFileInfo& file : files)
    {
        NArchiveEntry entry;
        entry.path = file.path;
        entry.path.replace(QLatin1Char('\\'), QLatin1Char('/'));
        entry.modified = NTimeDecoder::FromFileTime(file.modified);
        const NUnixMode mode((file.attributes & ATTRIBUTE_UNIX) != 0 ? file.attributes >> 16 : 0);
        if(!file.hasData)
        {
            entry.isDirectory = !file.isEmptyFile || (file.attributes & ATTRIBUTE_DIRECTORY) != 0;
            if(!file.isAnti)
            {
                reader.AddEntry(std::move(entry));
            }
            continue;
        }

        while(folder < info.folders.size() && folderFile >= info.fileCounts[folder])
        {
            folder++;
            folderFile = 0;
        }
        if(folder >= info.folders.size())
        {
            ThrowDamaged();
        }
        if(folderFile == 0)
        {
            const auto source = std::make_shared<const N7zFolder>(info.folders[folder]);
            reader.AddStream([archive = this->file, keyMaker = this->keys, source]
                             {
                                 NSourcePtr data = source->Open(archive, keyMaker);
                                 return data;
                             },
                             source->GetMemory());
            position = 0;
        }
        const quint64 size = info.fileSizes[stream];
        entry.size = static_cast<qint64>(size);
        entry.isExecutable = mode.IsExecutable();
        entry.isLinkData = mode.IsSymLink();
        entry.isEncrypted = info.folders[folder].IsEncrypted();
        reader.AddFile(std::move(entry), NPackedFile{ position, size, info.crcs[stream], {}, {} });
        position += size;
        folderFile++;
        stream++;
    }
}

}
