#include "NSqzFormat.h"

#include "NByteParser.h"
#include "NFileSource.h"
#include "NNameDecoder.h"
#include "NPackedReader.h"
#include "NSqzDecoder.h"
#include "NTimeDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 HEADER_SIZE = 8; // "HLSQZ", version, system, flags

// The first byte of a block. From MIN_FILE_BLOCK on it is the size of a file header.
constexpr quint8 BLOCK_END = 0;
constexpr quint8 BLOCK_COMMENT = 1;
constexpr quint8 MIN_FILE_BLOCK = 18;

// Returns the offset of the data.
quint64 AddItem(NPackedReader& reader, const NFileReaderPtr& file, quint64 offset, quint8 headerSize)
{
    constexpr quint8 METHOD_MASK = 0x0F;
    constexpr quint8 MAX_METHOD = 4;
    constexpr quint8 ATTRIBUTE_DIRECTORY = 0x10;
    NByteParser parser(file->ReadBlock(offset, quint64{ 1 } + headerSize));
    parser.Skip(1); // checksum
    const quint8 method = parser.ReadU8() & METHOD_MASK;
    const quint32 packedSize = parser.ReadLe32();
    const quint32 size = parser.ReadLe32();
    const quint32 time = parser.ReadLe32();
    const quint8 attributes = parser.ReadU8();
    const quint32 crc = parser.ReadLe32();
    const quint64 dataOffset = offset + 1 + headerSize;

    NArchiveEntry entry;
    entry.path = NNameDecoder::Decode(parser.ReadBytes(parser.GetLeft()), 0, NNameDecoder::MS_DOS);
    entry.path.replace(QLatin1Char('\\'), QLatin1Char('/'));
    entry.size = size;
    entry.modified = NTimeDecoder::FromDos(time);
    entry.isDirectory = (attributes & ATTRIBUTE_DIRECTORY) != 0;
    if(entry.isDirectory)
    {
        reader.AddEntry(std::move(entry));
    }
    else
    {
        reader.AddFile(std::move(entry), size, crc, [file, dataOffset, packedSize, method, size]
                       {
                           NSourcePtr source = std::make_unique<NFileSource>(file, dataOffset, packedSize);
                           if(method > MAX_METHOD)
                           {
                               ThrowUnsupported(QStringLiteral("SQZ %1").arg(method));
                           }
                           if(method > 0)
                           {
                               source = std::make_unique<NSqzDecoder>(MakeInput(std::move(source)), method, size);
                           }
                           return source;
                       });
    }
    return dataOffset + packedSize;
}

}

QStringList NSqzFormat::GetSuffixes() const
{
    return { QStringLiteral("sqz") };
}

bool NSqzFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = file.Peek(0, 5) == QByteArrayView("HLSQZ") && file.GetSize() > HEADER_SIZE;
    return isMatch;
}

NArchiveReaderPtr NSqzFormat::Open(const NFileReaderPtr& file) const
{
    auto reader = std::make_unique<NPackedReader>();
    quint64 offset = HEADER_SIZE;
    try
    {
        quint8 block = NByteParser(file->ReadBlock(offset, 1)).ReadU8();
        while(block != BLOCK_END)
        {
            offset++;
            if(block >= MIN_FILE_BLOCK)
            {
                offset = AddItem(*reader, file, offset, block);
            }
            else if(block == BLOCK_COMMENT)
            {
                constexpr quint64 COMMENT_HEADER_SIZE = 9;
                NByteParser header(file->ReadBlock(offset, COMMENT_HEADER_SIZE));
                header.Skip(sizeof(quint16));
                offset += COMMENT_HEADER_SIZE + header.ReadLe16();
            }
            else
            {
                offset += sizeof(quint16) + NByteParser(file->ReadBlock(offset, sizeof(quint16))).ReadLe16();
            }
            block = NByteParser(file->ReadBlock(offset, 1)).ReadU8();
        }
    }
    catch(const NArchiveError& error)
    {
        if(reader->GetEntries().isEmpty() || error.GetKind() != NArchiveErrorKind::DAMAGED)
        {
            throw;
        }
        reader->SetListError(error);
    }
    return reader;
}

}
