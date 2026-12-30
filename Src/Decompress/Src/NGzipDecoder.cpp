#include "NGzipDecoder.h"

#include "NCrc32.h"

namespace NoAdZip
{

namespace
{

constexpr quint8 MAGIC_1 = 0x1F;
constexpr quint8 MAGIC_2 = 0x8B;
constexpr quint8 METHOD_DEFLATE = 8;
constexpr quint8 FLAG_HEADER_CRC = 0x02;
constexpr quint8 FLAG_EXTRA = 0x04;
constexpr quint8 FLAG_NAME = 0x08;
constexpr quint8 FLAG_COMMENT = 0x10;
constexpr quint8 FLAG_RESERVED = 0xE0;
constexpr qsizetype MAX_TEXT_SIZE = 64 * 1024;

QByteArray ReadText(NInputBuffer& input)
{
    QByteArray text;
    char letter = static_cast<char>(input.ReadU8());
    while(letter != '\0')
    {
        if(text.size() >= MAX_TEXT_SIZE)
        {
            ThrowDamaged();
        }
        text.append(letter);
        letter = static_cast<char>(input.ReadU8());
    }
    return text;
}

}

NGzipDecoder::NGzipDecoder(NInputPtr input)
    : input(std::move(input))
    , inflate(this->input)
{
}

NGzipHeader NGzipDecoder::ReadHeader(NInputBuffer& input)
{
    std::array<quint8, 10> bytes;
    input.ReadExact(bytes.data(), bytes.size());
    const quint8 flags = bytes[3];
    if(bytes[0] != MAGIC_1 || bytes[1] != MAGIC_2 || bytes[2] != METHOD_DEFLATE || (flags & FLAG_RESERVED) != 0)
    {
        ThrowDamaged();
    }
    NGzipHeader header;
    const quint32 seconds = qFromLittleEndian<quint32>(bytes.data() + 4);
    if(seconds != 0)
    {
        header.modified = QDateTime::fromSecsSinceEpoch(seconds);
    }
    if(flags & FLAG_EXTRA)
    {
        input.Skip(input.ReadLe16());
    }
    if(flags & FLAG_NAME)
    {
        header.fileName = ReadText(input);
    }
    if(flags & FLAG_COMMENT)
    {
        static_cast<void>(ReadText(input));
    }
    if(flags & FLAG_HEADER_CRC)
    {
        input.Skip(sizeof(quint16));
    }
    return header;
}

bool NGzipDecoder::StartNextMember()
{
    if(this->isStarted)
    {
        const quint32 expectedCrc = this->input->ReadLe32();
        const quint32 expectedSize = this->input->ReadLe32();
        if(expectedCrc != this->crc || expectedSize != this->size)
        {
            throw NArchiveError(NArchiveErrorKind::CHECKSUM);
        }
        // Anything else after a complete member is padding.
        this->input->Fill();
        if(this->input->end - this->input->pos < 2 || this->input->pos[0] != MAGIC_1 || this->input->pos[1] != MAGIC_2)
        {
            return false;
        }
        this->inflate.Restart();
    }
    static_cast<void>(ReadHeader(*this->input));
    this->isStarted = true;
    this->crc = 0;
    this->size = 0;
    return true;
}

size_t NGzipDecoder::Read(quint8* out, size_t size)
{
    if(!this->isStarted)
    {
        StartNextMember();
    }
    size_t count = 0;
    while(!this->isFinished && count == 0)
    {
        count = this->inflate.Read(out, size);
        if(count == 0)
        {
            this->isFinished = !StartNextMember();
        }
    }
    this->crc = NCrc32::Update(this->crc, out, count);
    this->size += static_cast<quint32>(count);
    return count;
}

}
