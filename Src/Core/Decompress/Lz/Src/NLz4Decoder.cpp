#include "NLz4Decoder.h"

namespace NoAdZip
{

namespace
{

constexpr size_t HISTORY_SIZE = 64 * 1024;
constexpr size_t LEGACY_BLOCK_SIZE = 8 * 1024 * 1024;
constexpr quint32 SKIPPABLE_MAGIC = 0x184D2A50; // the lowest 4 bits can have any value
constexpr quint32 SKIPPABLE_MASK = 0xFFFFFFF0;
constexpr quint32 UNPACKED_FLAG = 0x80000000;
constexpr size_t MIN_MATCH = 4;
constexpr size_t PADDING = 16; // copies may read this much too far

}

NLz4Decoder::NLz4Decoder(NInputPtr input)
    : NWindowDecoder(HISTORY_SIZE, 0)
    , input(std::move(input))
{
}

void NLz4Decoder::ReadFrameHeader()
{
    quint32 magic = this->pendingMagic;
    this->pendingMagic = 0;
    while(true)
    {
        if(magic == 0)
        {
            if(this->input->IsAtEnd())
            {
                if(this->isFirstFrame)
                {
                    ThrowDamaged();
                }
                this->isFinished = true;
                return;
            }
            magic = this->input->ReadLe32();
        }
        if((magic & SKIPPABLE_MASK) != SKIPPABLE_MAGIC)
        {
            break;
        }
        this->input->Skip(this->input->ReadLe32());
        this->isFirstFrame = false;
        magic = 0;
    }

    if(magic == MAGIC)
    {
        ReadStandardHeader();
        this->frame = NFrameKind::STANDARD;
    }
    else if(magic == LEGACY_MAGIC)
    {
        this->maxBlockSize = LEGACY_BLOCK_SIZE;
        this->hasBlockChecksum = false;
        this->hasContentChecksum = false;
        this->frame = NFrameKind::LEGACY;
    }
    else if(this->isFirstFrame)
    {
        ThrowDamaged();
    }
    else
    {
        this->isFinished = true; // something else after the last frame
        return;
    }
    this->isFirstFrame = false;
    this->contentHash.Reset();
    ResetWindow(HISTORY_SIZE, this->maxBlockSize);
}

void NLz4Decoder::ReadStandardHeader()
{
    constexpr quint8 VERSION_MASK = 0xC0;
    constexpr quint8 VERSION = 0x40;
    std::array<quint8, 2 + 8 + 4> header{};
    size_t size = 2;
    this->input->ReadExact(header.data(), size);
    const quint8 flags = header[0];
    if((flags & VERSION_MASK) != VERSION)
    {
        ThrowUnsupported(QStringLiteral("LZ4"));
    }
    const bool hasContentSize = (flags & 0x08) != 0;
    const bool hasDictionary = (flags & 0x01) != 0;
    if(hasContentSize)
    {
        this->input->ReadExact(header.data() + size, 8);
        size += 8;
    }
    if(hasDictionary)
    {
        this->input->ReadExact(header.data() + size, 4);
        size += 4;
    }
    NXxHash32 hash;
    hash.Update(header.data(), size);
    if(this->input->ReadU8() != static_cast<quint8>(hash.GetResult() >> 8))
    {
        ThrowDamaged();
    }
    if(hasDictionary)
    {
        ThrowUnsupported(QStringLiteral("LZ4 dictionary"));
    }
    this->hasBlockChecksum = (flags & 0x10) != 0;
    this->hasContentChecksum = (flags & 0x04) != 0;
    const unsigned sizeCode = (header[1] >> 4) & 7;
    if(sizeCode < 4)
    {
        ThrowDamaged();
    }
    this->maxBlockSize = size_t{ 1 } << (8 + 2 * sizeCode); // 64 KB to 4 MB
}

void NLz4Decoder::Decode()
{
    if(this->frame == NFrameKind::NONE)
    {
        ReadFrameHeader();
        return; // the window has changed
    }

    if(this->frame == NFrameKind::LEGACY)
    {
        if(this->input->IsAtEnd())
        {
            this->isFinished = true;
            return;
        }
        const quint32 packedSize = this->input->ReadLe32();
        if(packedSize == MAGIC || packedSize == LEGACY_MAGIC || (packedSize & SKIPPABLE_MASK) == SKIPPABLE_MAGIC)
        {
            this->pendingMagic = packedSize;
            this->frame = NFrameKind::NONE;
            return;
        }
        ReadBlock(packedSize, true);
        return;
    }

    const quint32 blockHeader = this->input->ReadLe32();
    if(blockHeader == 0)
    {
        if(this->hasContentChecksum && this->input->ReadLe32() != this->contentHash.GetResult())
        {
            throw NArchiveError(NArchiveErrorKind::CHECKSUM);
        }
        this->frame = NFrameKind::NONE;
        return;
    }
    ReadBlock(blockHeader & ~UNPACKED_FLAG, (blockHeader & UNPACKED_FLAG) == 0);
}

void NLz4Decoder::ReadBlock(size_t packedSize, bool isPacked)
{
    // Data that does not get smaller can grow a little in the old format.
    if(packedSize > this->maxBlockSize + this->maxBlockSize / 255 + PADDING)
    {
        ThrowDamaged();
    }
    this->packed.resize(packedSize + PADDING);
    this->input->ReadExact(this->packed.data(), packedSize);
    if(this->hasBlockChecksum)
    {
        NXxHash32 hash;
        hash.Update(this->packed.data(), packedSize);
        if(this->input->ReadLe32() != hash.GetResult())
        {
            throw NArchiveError(NArchiveErrorKind::CHECKSUM);
        }
    }

    const size_t start = this->writePos;
    if(isPacked)
    {
        quint8* const out = this->window + start;
        this->writePos = static_cast<size_t>(DecodeBlock(this->window, out, out + this->maxBlockSize, std::span(this->packed.data(), packedSize)) - this->window);
    }
    else
    {
        if(packedSize > this->maxBlockSize)
        {
            ThrowDamaged();
        }
        std::memcpy(this->window + start, this->packed.data(), packedSize);
        this->writePos += packedSize;
    }
    if(this->hasContentChecksum)
    {
        this->contentHash.Update(this->window + start, this->writePos - start);
    }
}

std::vector<quint8> NLz4Decoder::UnpackBlock(std::span<const quint8> packed, size_t maxSize, bool hasPadding)
{
    std::vector<quint8> data(packed.size() + PADDING);
    std::ranges::copy(packed, data.begin());
    std::vector<quint8> out(maxSize + 2 * PADDING);
    const quint8* const outEnd = DecodeBlock(out.data(), out.data(), out.data() + maxSize, std::span(data.data(), packed.size()), hasPadding);
    out.resize(static_cast<size_t>(outEnd - out.data()));
    return out;
}

quint8* NLz4Decoder::DecodeBlock(const quint8* start, quint8* out, const quint8* outEnd, std::span<const quint8> packed, bool hasPadding)
{
    const quint8* data = packed.data();
    const quint8* const dataEnd = data + packed.size();
    const auto readLength = [&data, dataEnd](size_t length)
    {
        quint8 part = 0xFF;
        while(part == 0xFF)
        {
            if(data >= dataEnd)
            {
                ThrowDamaged();
            }
            part = *data++;
            length += part;
        }
        return length;
    };

    while(data < dataEnd && !(hasPadding && out == outEnd))
    {
        const quint32 token = *data++;
        size_t literalCount = token >> 4;
        if(literalCount == 15)
        {
            literalCount = readLength(literalCount);
        }
        if(hasPadding)
        {
            literalCount = std::min(literalCount, static_cast<size_t>(outEnd - out));
        }
        if(literalCount > static_cast<size_t>(dataEnd - data) || literalCount > static_cast<size_t>(outEnd - out))
        {
            ThrowDamaged();
        }
        if(literalCount <= PADDING)
        {
            std::memcpy(out, data, PADDING);
        }
        else
        {
            std::memcpy(out, data, literalCount);
        }
        out += literalCount;
        data += literalCount;
        if(data == dataEnd || (hasPadding && out == outEnd))
        {
            break; // the last sequence has only literals
        }

        if(dataEnd - data < 2)
        {
            ThrowDamaged();
        }
        const size_t distance = qFromLittleEndian<quint16>(data);
        data += 2;
        size_t length = token & 15;
        if(length == 15)
        {
            length = readLength(length);
        }
        length += MIN_MATCH;
        if(hasPadding)
        {
            length = std::min(length, static_cast<size_t>(outEnd - out));
        }
        if(distance == 0 || distance > static_cast<size_t>(out - start) || length > static_cast<size_t>(outEnd - out))
        {
            ThrowDamaged();
        }
        CopyMatchTo(out, distance, length);
        out += length;
    }
    return out;
}

}
