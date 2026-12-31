#include "NLzopDecoder.h"

#include <QtEndian>

#include "NArchiveError.h"
#include "NCrc32.h"
#include "NLzoBlock.h"
#include "NTimeDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 FLAG_ADLER_UNPACKED = 0x0001;
constexpr quint32 FLAG_ADLER_PACKED = 0x0002;
constexpr quint32 FLAG_EXTRA = 0x0040;
constexpr quint32 FLAG_CRC_UNPACKED = 0x0100;
constexpr quint32 FLAG_CRC_PACKED = 0x0200;
constexpr quint32 FLAG_MANY_PARTS = 0x0400;
constexpr quint32 FLAG_FILTER = 0x0800;
constexpr quint32 MAX_BLOCK_SIZE = 64 * 1024 * 1024;

quint32 GetAdler32(std::span<const quint8> data)
{
    constexpr quint32 MODULUS = 65521;
    constexpr size_t MAX_RUN = 5552; // bytes before the sums can overflow
    quint32 low = 1;
    quint32 high = 0;
    while(!data.empty())
    {
        const size_t size = std::min(data.size(), MAX_RUN);
        for(const quint8 value : data.first(size))
        {
            low += value;
            high += low;
        }
        low %= MODULUS;
        high %= MODULUS;
        data = data.subspan(size);
    }
    return (high << 16) | low;
}

quint16 ReadBe16(NInputBuffer& input)
{
    const quint16 high = input.ReadU8();
    return static_cast<quint16>((high << 8) | input.ReadU8());
}

}

NLzopDecoder::NLzopDecoder(NInputPtr input)
    : input(std::move(input))
{
}

NLzopHeader NLzopDecoder::ReadHeader(NInputBuffer& input)
{
    constexpr quint64 MAGIC_SIZE = 9;
    constexpr quint16 FIRST_VERSION_WITH_LEVEL = 0x0940;
    input.Skip(MAGIC_SIZE);
    const quint16 version = ReadBe16(input);
    input.Skip(sizeof(quint16)); // version of the library
    const bool hasLevel = version >= FIRST_VERSION_WITH_LEVEL;
    if(hasLevel)
    {
        input.Skip(sizeof(quint16)); // version needed
    }
    input.Skip(hasLevel ? 2 : 1); // method and level: all of them unpack in the same way
    NLzopHeader header;
    header.flags = input.ReadBe32();
    if((header.flags & (FLAG_FILTER | FLAG_MANY_PARTS)) != 0)
    {
        ThrowUnsupported(QStringLiteral("lzop filter"));
    }
    input.Skip(sizeof(quint32)); // mode
    header.modified = NTimeDecoder::FromUnix(input.ReadBe32());
    if(hasLevel)
    {
        input.Skip(sizeof(quint32)); // upper half of the time
    }
    header.fileName = input.ReadBytes(input.ReadU8());
    input.Skip(sizeof(quint32)); // checksum
    if((header.flags & FLAG_EXTRA) != 0)
    {
        input.Skip(input.ReadBe32());
        input.Skip(sizeof(quint32));
    }
    return header;
}

bool NLzopDecoder::ReadBlock()
{
    while(true)
    {
        if(!this->header)
        {
            this->input->Fill();
            if(this->input->IsAtEnd())
            {
                return false;
            }
            this->header = ReadHeader(*this->input);
        }
        const quint32 size = this->input->ReadBe32();
        if(size == 0)
        {
            // Another file can follow. Everything else after the end is ignored.
            this->header.reset();
            this->input->Fill();
            if(this->input->IsAtEnd() || qFromLittleEndian<quint32>(this->input->pos) != MAGIC)
            {
                return false;
            }
            continue;
        }
        const quint32 packedSize = this->input->ReadBe32();
        if(size > MAX_BLOCK_SIZE || packedSize > size)
        {
            ThrowDamaged();
        }
        const quint32 flags = this->header->flags;
        const std::optional<quint32> adler = (flags & FLAG_ADLER_UNPACKED) != 0 ? std::optional(this->input->ReadBe32()) : std::nullopt;
        const std::optional<quint32> crc = (flags & FLAG_CRC_UNPACKED) != 0 ? std::optional(this->input->ReadBe32()) : std::nullopt;
        if(packedSize < size)
        {
            // The checksums of the packed data add nothing to those of the unpacked data.
            this->input->Skip(((flags & FLAG_ADLER_PACKED) != 0 ? sizeof(quint32) : 0) + ((flags & FLAG_CRC_PACKED) != 0 ? sizeof(quint32) : 0));
        }
        this->block.resize(size);
        if(packedSize == size)
        {
            this->input->ReadExact(this->block.data(), size);
        }
        else
        {
            this->packed.resize(packedSize);
            this->input->ReadExact(this->packed.data(), packedSize);
            if(NLzoBlock::Unpack(this->packed, this->block) != size)
            {
                ThrowDamaged();
            }
        }
        if((adler && *adler != GetAdler32(this->block)) || (crc && *crc != NCrc32::Update(0, this->block.data(), size)))
        {
            throw NArchiveError(NArchiveErrorKind::CHECKSUM);
        }
        this->readPos = 0;
        return true;
    }
}

size_t NLzopDecoder::Read(quint8* out, size_t size)
{
    if(this->readPos == this->block.size() && !ReadBlock())
    {
        return 0;
    }
    const size_t count = std::min(size, this->block.size() - this->readPos);
    std::memcpy(out, this->block.data() + this->readPos, count);
    this->readPos += count;
    return count;
}

}
