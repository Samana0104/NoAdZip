#include "NCabBlockSource.h"

#include <QtEndian>

#include "NArchiveError.h"
#include "NByteParser.h"
#include "NQuantumDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 BLOCK_HEADER_SIZE = 8;

// The XOR of all 32 bit words. The bytes that are left over count in reverse order.
quint32 AddChecksum(quint32 sum, const QByteArray& data)
{
    const char* bytes = data.constData();
    const qsizetype size = data.size();
    qsizetype pos = 0;
    for(; pos + 4 <= size; pos += 4)
    {
        sum ^= qFromLittleEndian<quint32>(bytes + pos);
    }
    quint32 rest = 0;
    for(; pos < size; pos++)
    {
        rest = (rest << 8) | static_cast<quint8>(bytes[pos]);
    }
    return sum ^ rest;
}

}

NCabBlockSource::NCabBlockSource(NFileReaderPtr file, std::shared_ptr<const NCabFolder> folder)
    : file(std::move(file))
    , folder(std::move(folder))
{
}

void NCabBlockSource::ReadBlock()
{
    const NCabSegment& current = this->folder->segments[this->segment];
    if(this->blockIndex == 0)
    {
        this->offset = current.offset;
    }
    const QByteArray header = this->file->ReadBlock(this->offset, BLOCK_HEADER_SIZE + current.reservedSize);
    NByteParser parser(header);
    const quint32 expectedSum = parser.ReadLe32();
    const quint16 packedSize = parser.ReadLe16();
    this->offset += static_cast<quint64>(header.size());
    this->block = this->file->ReadBlock(this->offset, packedSize);
    this->offset += packedSize;
    this->readPos = 0;
    if(expectedSum != 0 && AddChecksum(AddChecksum(0, this->block), header.mid(sizeof(quint32))) != expectedSum)
    {
        throw NArchiveError(NArchiveErrorKind::CHECKSUM);
    }
    if((this->folder->method & NCabFolder::KIND_MASK) == NCabFolder::KIND_QUANTUM)
    {
        // The decoder looks for this byte to find the next frame, but cabinets leave it out.
        this->block.append(static_cast<char>(NQuantumDecoder::FRAME_END));
    }

    this->blockIndex++;
    if(this->blockIndex == current.blockCount)
    {
        this->segment++;
        this->blockIndex = 0;
    }
}

size_t NCabBlockSource::Read(quint8* out, size_t size)
{
    while(this->readPos == this->block.size())
    {
        if(this->segment == this->folder->segments.size())
        {
            if(this->folder->isIncomplete)
            {
                throw NArchiveError(NArchiveErrorKind::MISSING_VOLUME, QStringLiteral("cab"));
            }
            return 0;
        }
        ReadBlock();
    }
    const size_t count = std::min(size, static_cast<size_t>(this->block.size() - this->readPos));
    std::memcpy(out, this->block.constData() + this->readPos, count);
    this->readPos += static_cast<qsizetype>(count);
    return count;
}

}
