#include "NAceDecoder.h"

#include <QtEndian>

#include "NWordSwapSource.h"

namespace NoAdZip
{

namespace
{

constexpr unsigned MIN_WINDOW_BITS = 10;
constexpr unsigned MAX_WINDOW_BITS = 22;
constexpr unsigned MAX_CODE_BITS = 11;
constexpr quint32 OLD_DISTANCE_SYMBOL = 256;
constexpr quint32 DISTANCE_SYMBOL = 260;
constexpr quint32 MODE_SYMBOL = DISTANCE_SYMBOL + MAX_WINDOW_BITS + 1;
constexpr size_t MAIN_SYMBOLS = MODE_SYMBOL + 1;
constexpr size_t LENGTH_SYMBOLS = 255;
constexpr unsigned BLOCK_SIZE_BITS = 15;
constexpr size_t MAX_MATCH = LENGTH_SYMBOLS + 4;

}

NAceDecoder::NAceDecoder(std::vector<NAceFile> files)
    : files(std::move(files))
{
    quint64 totalSize = 0;
    unsigned windowBits = MIN_WINDOW_BITS;
    for(const NAceFile& file : this->files)
    {
        totalSize += file.size;
        windowBits = std::max(windowBits, std::min(file.windowBits, MAX_WINDOW_BITS));
    }
    this->historySize = static_cast<size_t>(std::min<quint64>(totalSize, size_t{ 1 } << windowBits));
    this->capacity = this->historySize * 2 + CHUNK_SIZE + MAX_MATCH;
    this->window = std::make_unique_for_overwrite<quint8[]>(this->capacity);
}

bool NAceDecoder::OpenNextFile()
{
    if(this->fileIndex == this->files.size())
    {
        return false;
    }
    const NAceFile& file = this->files[this->fileIndex++];
    this->method = file.method;
    this->fileSize = file.size;
    this->filePos = 0;
    if(this->fileSize == 0)
    {
        return true;
    }
    NSourcePtr source = file.open();
    if(this->method == NAceMethod::STORE)
    {
        this->stored = std::move(source);
    }
    else
    {
        this->bits.reset();
        this->input = MakeInput(std::make_unique<NWordSwapSource>(std::move(source)));
        this->bits.emplace(*this->input);
        this->blockLeft = 0;
        this->distances.fill(0);
        this->lastDelta = 0;
        this->programRest.clear();
        this->nextMode.reset();
        this->sound.reset();
        this->picture.reset();
        this->mode = {};
        if(!this->mainCodes)
        {
            this->mainCodes = std::make_unique<NAceCodes>();
            this->lengthCodes = std::make_unique<NAceCodes>();
        }
    }
    return true;
}

size_t NAceDecoder::Read(quint8* out, size_t size)
{
    while(this->output.empty())
    {
        if(this->filePos < this->fileSize)
        {
            Produce();
        }
        else if(!OpenNextFile())
        {
            return 0;
        }
    }
    const size_t count = std::min(size, this->output.size());
    std::memcpy(out, this->output.data(), count);
    this->output = this->output.subspan(count);
    return count;
}

void NAceDecoder::Produce()
{
    this->buffer.clear();
    if(this->method == NAceMethod::STORE)
    {
        ProduceStored();
    }
    else
    {
        if(this->nextMode)
        {
            if(this->method != NAceMethod::BLOCKED)
            {
                ThrowDamaged();
            }
            const NAceMode newMode = *this->nextMode;
            this->nextMode.reset();
            SetMode(newMode);
        }
        switch(this->mode.kind)
        {
        case NAceModeKind::LZ77:
            this->output = DecodeLz77(CHUNK_SIZE, static_cast<size_t>(this->fileSize - this->filePos));
            break;
        case NAceModeKind::PROGRAM:
            ProduceProgram();
            break;
        case NAceModeKind::DELTA:
            ProduceDelta();
            break;
        case NAceModeKind::PICTURE:
            ProducePicture();
            break;
        default:
            ProduceSound();
            break;
        }
    }
    this->filePos += this->output.size();
    if(this->filePos > this->fileSize)
    {
        ThrowDamaged();
    }
}

void NAceDecoder::SetMode(const NAceMode& newMode)
{
    const bool isNewKind = newMode.kind != this->mode.kind;
    if(newMode.kind != NAceModeKind::PROGRAM && !this->programRest.empty())
    {
        this->buffer = std::move(this->programRest);
        this->programRest.clear();
    }
    if(newMode.IsSound())
    {
        if(isNewKind)
        {
            this->sound.emplace(newMode.kind);
        }
        // Sound comes in groups of four bytes.
        constexpr quint64 GROUP_SIZE = 4;
        this->sound->Restart();
        this->soundLeft = static_cast<size_t>((this->fileSize - this->filePos - static_cast<quint64>(this->buffer.size())) / GROUP_SIZE * GROUP_SIZE);
    }
    else if(newMode.kind == NAceModeKind::PICTURE && isNewKind)
    {
        this->picture = std::make_unique<NAcePicture>(*this->bits);
    }
    this->mode = newMode;
}

void NAceDecoder::ProduceStored()
{
    const size_t size = static_cast<size_t>(std::min<quint64>(CHUNK_SIZE, this->fileSize - this->filePos));
    MakeRoom(size);
    quint8* const data = this->window.get() + this->windowPos;
    this->stored->ReadExact(data, size);
    this->windowPos += size;
    this->output = std::span(data, size);
}

void NAceDecoder::ProduceProgram()
{
    // The targets of jumps and calls were made absolute, so that the same target always looks the same.
    constexpr quint8 CALL_CODE = 0xE8;
    constexpr quint8 JUMP_CODE = 0xE9;
    constexpr size_t LONG_SIZE = 5;
    constexpr size_t SHORT_SIZE = 3;
    this->buffer = std::move(this->programRest);
    this->programRest.clear();
    const quint64 left = this->fileSize - this->filePos;
    if(left > this->buffer.size())
    {
        const std::span<const quint8> data = DecodeLz77(CHUNK_SIZE, static_cast<size_t>(left - this->buffer.size()));
        this->buffer.insert(this->buffer.end(), data.begin(), data.end());
    }
    const bool isEnd = this->buffer.size() == left;
    size_t pos = 0;
    while(pos < this->buffer.size())
    {
        quint8* const code = this->buffer.data() + pos;
        if(*code != CALL_CODE && *code != JUMP_CODE)
        {
            pos++;
            continue;
        }
        if(this->buffer.size() - pos < LONG_SIZE)
        {
            break;
        }
        const auto address = static_cast<quint32>(this->filePos + pos);
        if(*code == CALL_CODE && this->mode.hasWideCalls)
        {
            qToLittleEndian<quint32>(qFromLittleEndian<quint32>(code + 1) - address, code + 1);
            pos += LONG_SIZE;
        }
        else
        {
            qToLittleEndian<quint16>(static_cast<quint16>(qFromLittleEndian<quint16>(code + 1) - address), code + 1);
            pos += SHORT_SIZE;
        }
    }
    if(!isEnd)
    {
        this->programRest.assign(this->buffer.begin() + static_cast<ptrdiff_t>(pos), this->buffer.end());
        this->buffer.resize(pos);
    }
    this->output = this->buffer;
}

void NAceDecoder::ProduceDelta()
{
    // The bytes were sorted into planes, and each one is stored as the difference to the byte before.
    const size_t size = this->mode.deltaSize;
    const size_t planes = this->mode.deltaPlanes;
    if(size == 0 || planes == 0 || size % planes != 0)
    {
        ThrowDamaged();
    }
    std::vector<quint8> data;
    data.reserve(size);
    while(data.size() < size && !(data.empty() && this->nextMode))
    {
        const size_t left = size - data.size();
        const std::span<const quint8> part = DecodeLz77(std::min(CHUNK_SIZE, left), left);
        data.insert(data.end(), part.begin(), part.end());
    }
    const size_t firstSize = this->buffer.size();
    if(!data.empty())
    {
        for(quint8& value : data)
        {
            this->lastDelta += value;
            value = this->lastDelta;
        }
        const size_t planeSize = size / planes;
        this->buffer.resize(firstSize + size);
        quint8* out = this->buffer.data() + firstSize;
        for(size_t pos = 0; pos < planeSize; pos++)
        {
            for(size_t plane = 0; plane < planes; plane++)
            {
                *out++ = data[plane * planeSize + pos];
            }
        }
    }
    this->output = this->buffer;
}

void NAceDecoder::ProduceSound()
{
    const size_t firstSize = this->buffer.size();
    const size_t count = std::min(CHUNK_SIZE, this->soundLeft);
    if(count == 0)
    {
        ThrowDamaged();
    }
    this->nextMode = this->sound->Decode(*this->bits, this->buffer, count);
    this->soundLeft -= this->buffer.size() - firstSize;
    AddToWindow(std::span(this->buffer).subspan(firstSize));
    this->output = this->buffer;
}

void NAceDecoder::ProducePicture()
{
    const size_t firstSize = this->buffer.size();
    this->nextMode = this->picture->DecodeRow(*this->bits, this->buffer);
    // The last row can be longer than the rest of the file.
    this->buffer.resize(static_cast<size_t>(std::min<quint64>(this->buffer.size(), this->fileSize - this->filePos)));
    AddToWindow(std::span(this->buffer).subspan(std::min(firstSize, this->buffer.size())));
    this->output = this->buffer;
}

void NAceDecoder::MakeRoom(size_t size)
{
    if(this->capacity - this->windowPos < size)
    {
        const size_t kept = std::min(this->windowPos, this->historySize);
        std::memmove(this->window.get(), this->window.get() + this->windowPos - kept, kept);
        this->windowPos = kept;
    }
}

void NAceDecoder::AddToWindow(std::span<const quint8> data)
{
    // Only the end matters if there is more than fits.
    const std::span<const quint8> used = data.last(std::min(data.size(), this->historySize));
    MakeRoom(used.size());
    std::ranges::copy(used, this->window.get() + this->windowPos);
    this->windowPos += used.size();
}

void NAceDecoder::ReadCodes()
{
    this->mainCodes->Read(*this->bits, MAX_CODE_BITS, MAIN_SYMBOLS);
    this->lengthCodes->Read(*this->bits, MAX_CODE_BITS, LENGTH_SYMBOLS);
    this->blockLeft = this->bits->Read(BLOCK_SIZE_BITS);
    if(this->blockLeft == 0)
    {
        ThrowDamaged();
    }
}

std::span<const quint8> NAceDecoder::DecodeLz77(size_t goal, size_t limit)
{
    constexpr size_t MAX_NEAR = 255;
    constexpr size_t MAX_MIDDLE = 8191;
    const size_t wanted = std::min(goal, limit);
    MakeRoom(wanted + MAX_MATCH);
    NMsbBitReader& reader = *this->bits;
    quint8* const start = this->window.get() + this->windowPos;
    quint8* out = start;
    while(static_cast<size_t>(out - start) < wanted)
    {
        if(this->blockLeft == 0)
        {
            ReadCodes();
        }
        this->blockLeft--;
        reader.Fill();
        const quint32 symbol = this->mainCodes->Decode(reader);
        if(symbol < OLD_DISTANCE_SYMBOL)
        {
            *out++ = static_cast<quint8>(symbol);
            continue;
        }
        if(symbol >= MODE_SYMBOL)
        {
            if(symbol > MODE_SYMBOL || this->nextMode)
            {
                ThrowDamaged();
            }
            this->nextMode = NAceMode::Read(reader);
            break;
        }

        size_t distance = 0;
        size_t length = 0;
        if(symbol < DISTANCE_SYMBOL)
        {
            const size_t age = symbol - OLD_DISTANCE_SYMBOL;
            distance = this->distances[age];
            std::copy_backward(this->distances.begin(), this->distances.begin() + static_cast<ptrdiff_t>(age), this->distances.begin() + static_cast<ptrdiff_t>(age) + 1);
            length = age > 1 ? 3 : 2;
        }
        else
        {
            const quint32 size = symbol - DISTANCE_SYMBOL;
            distance = size < 2 ? size : (size_t{ 1 } << (size - 1)) + reader.Take(size - 1);
            std::copy_backward(this->distances.begin(), this->distances.end() - 1, this->distances.end());
            length = 2;
            length += distance > MAX_NEAR ? 1 : 0;
            length += distance > MAX_MIDDLE ? 1 : 0;
            reader.Fill();
        }
        this->distances.front() = distance;
        distance++;
        length += this->lengthCodes->Decode(reader);
        const size_t done = static_cast<size_t>(out - start);
        if(distance > this->windowPos + done || length > limit - done) [[unlikely]]
        {
            ThrowDamaged();
        }
        for(const quint8* const end = out + length; out < end; out++)
        {
            *out = *(out - distance);
        }
    }
    const size_t count = static_cast<size_t>(out - start);
    this->windowPos += count;
    return std::span(start, count);
}

}
