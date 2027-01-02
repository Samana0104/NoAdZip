#include "NZpaqBlock.h"

#include "NArchiveError.h"
#include "NFuzzMode.h"

namespace NoAdZip
{

namespace
{

constexpr size_t BATCH_SIZE = 64 * 1024;
constexpr quint64 STEPS_PER_BYTE = 1024; // more than any real filter needs
constexpr quint64 STEPS_PER_CELL = 64;   // for filters that work on all data at the end, such as BWT
constexpr quint32 END_INPUT = 0xFFFFFFFF;
constexpr quint8 SEGMENT_START = 1;
constexpr quint8 BLOCK_END = 255;
constexpr quint8 END_WITH_HASH = 253;
constexpr quint8 END_WITHOUT_HASH = 254;
constexpr size_t HASH_SIZE = 20;

QByteArray ReadText(NInputBuffer& input)
{
    constexpr qsizetype MAX_SIZE = 65535;
    QByteArray text;
    while(const quint8 letter = input.ReadU8())
    {
        if(text.size() == MAX_SIZE)
        {
            ThrowDamaged();
        }
        text.append(static_cast<char>(letter));
    }
    return text;
}

}

QByteArray NZpaqBlock::GetMark()
{
    const QByteArray mark = QByteArrayLiteral("\x37\x6B\x53\x74\xA0\x31\x83\xD3\x8C\xB2\x28\xB0\xD3zPQ");
    return mark;
}

NZpaqBlock::NZpaqBlock(NInputPtr input)
    : input(std::move(input))
{
    constexpr quint8 MAX_LEVEL = 2;
    const QByteArray mark = GetMark();
    QByteArray start = this->input->ReadBytes(static_cast<size_t>(mark.size() - LOCATOR_SIZE));
    if(!mark.endsWith(start))
    {
        start += this->input->ReadBytes(static_cast<size_t>(LOCATOR_SIZE));
        if(start != mark)
        {
            ThrowDamaged();
        }
    }
    const quint8 level = this->input->ReadU8();
    const quint8 type = this->input->ReadU8();
    if(level == 0 || level > MAX_LEVEL || type != 1)
    {
        ThrowUnsupported(QStringLiteral("ZPAQ %1.%2").arg(level).arg(type));
    }

    const quint16 headerSize = this->input->ReadLe16();
    const QByteArray header = this->input->ReadBytes(headerSize);
    const auto* next = reinterpret_cast<const quint8*>(header.constData());
    const quint8* const end = next + header.size();
    const auto take = [&next, end]
    {
        if(next == end)
        {
            ThrowDamaged();
        }
        return *next++;
    };
    for(int& bits : this->arrayBits)
    {
        bits = take();
        if(bits > NZpaqMachine::MAX_BITS)
        {
            ThrowDamaged();
        }
    }
    this->components.resize(take());
    for(NZpaqModel::NComponent& component : this->components)
    {
        const quint8 kind = take();
        component.kind = static_cast<NZpaqModel::NKind>(kind);
        const size_t argCount = NZpaqModel::GetDescriptionSize(kind) - 1;
        for(size_t index = 0; index < argCount; index++)
        {
            component.args[index] = take();
        }
    }
    if(take() != 0 || next == end || end[-1] != 0)
    {
        ThrowDamaged();
    }
    this->program.assign(next, end);
}

quint64 NZpaqBlock::GetMemory() const
{
    const auto& bits = this->arrayBits;
    const quint64 filterMemory = (quint64{ 4 } << bits[2]) + (quint64{ 1 } << bits[3]);
    const quint64 programMemory = this->components.empty() ? 0 : (quint64{ 4 } << bits[0]) + (quint64{ 1 } << bits[1]);
    const quint64 total = filterMemory + programMemory + NZpaqModel::GetMemory(this->components);
    return total;
}

std::optional<NZpaqBlock::NSegment> NZpaqBlock::Next()
{
    std::optional<NSegment> segment;
    const quint8 mark = this->input->ReadU8();
    if(mark == SEGMENT_START)
    {
        segment.emplace();
        segment->name = ReadText(*this->input);
        segment->comment = ReadText(*this->input);
        if(this->input->ReadU8() != 0)
        {
            ThrowDamaged();
        }
        this->isStarted = false;
        this->isDataEnd = false;
        this->isSegmentEnd = false;
        this->ready.clear();
        this->readyPos = 0;
        this->hash.reset();
    }
    else if(mark != BLOCK_END)
    {
        ThrowDamaged();
    }
    return segment;
}

void NZpaqBlock::Prepare()
{
    constexpr quint64 MAX_MEMORY = (IS_FUZZING ? 32ULL : 1536ULL) * 1024 * 1024;
    if(GetMemory() > MAX_MEMORY)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    if(!this->components.empty())
    {
        this->model.emplace(this->components, NZpaqMachine(this->program, this->arrayBits[0], this->arrayBits[1]));
    }
    this->isPrepared = true;
}

size_t NZpaqBlock::Read(quint8* out, size_t size)
{
    while(this->readyPos == this->ready.size() && !this->isSegmentEnd)
    {
        this->ready.clear();
        this->readyPos = 0;
        if(this->isDataEnd && !this->isFilterRunning)
        {
            FinishSegment(this->input->ReadU8());
        }
        else
        {
            Fill();
            this->hash.addData(QByteArrayView(this->ready.data(), static_cast<qsizetype>(this->ready.size())));
        }
    }
    const size_t count = std::min(size, this->ready.size() - this->readyPos);
    if(count > 0)
    {
        std::memcpy(out, this->ready.data() + this->readyPos, count);
        this->readyPos += count;
    }
    return count;
}

void NZpaqBlock::Fill()
{
    if(!this->isPrepared)
    {
        Prepare();
    }
    if(this->filterState == NFilterState::UNKNOWN)
    {
        ReadFilter();
    }
    if(this->isFilterRunning)
    {
        this->isFilterRunning = !this->filter->Run(&this->ready, BATCH_SIZE, this->steps);
        this->steps += this->ready.size() * STEPS_PER_BYTE;
        return;
    }
    if(!this->model && this->filterState == NFilterState::NONE)
    {
        FillStored();
        return;
    }
    while(this->ready.size() < BATCH_SIZE && !this->isFilterRunning && !this->isDataEnd)
    {
        const std::optional<quint8> value = ReadByte();
        this->isDataEnd = !value;
        if(this->filterState == NFilterState::PROGRAM)
        {
            RunFilter(value ? *value : END_INPUT);
        }
        else if(value)
        {
            this->ready.push_back(*value);
        }
    }
}

void NZpaqBlock::FillStored()
{
    if(this->current == 0)
    {
        this->current = this->input->ReadBe32();
        this->isDataEnd = this->current == 0;
    }
    const size_t count = std::min<size_t>(this->current, BATCH_SIZE);
    this->ready.resize(count);
    this->input->ReadExact(this->ready.data(), count);
    this->current -= static_cast<quint32>(count);
}

void NZpaqBlock::ReadFilter()
{
    const auto read = [this]
    {
        const std::optional<quint8> value = ReadByte();
        if(!value)
        {
            ThrowDamaged();
        }
        return *value;
    };
    const quint8 type = read();
    if(type > 1)
    {
        ThrowDamaged();
    }
    if(type == 0)
    {
        this->filterState = NFilterState::NONE;
        return;
    }
    const size_t lowSize = read();
    const size_t size = lowSize | static_cast<size_t>(read()) << 8;
    if(size == 0)
    {
        ThrowDamaged();
    }
    std::vector<quint8> code(size);
    for(quint8& value : code)
    {
        value = read();
    }
    this->filter.emplace(code, this->arrayBits[2], this->arrayBits[3]);
    this->steps = this->filter->GetArraySize() * STEPS_PER_CELL;
    this->filterState = NFilterState::PROGRAM;
}

void NZpaqBlock::RunFilter(quint32 value)
{
    const size_t oldSize = this->ready.size();
    this->steps += STEPS_PER_BYTE;
    this->filter->Start(value);
    this->isFilterRunning = !this->filter->Run(&this->ready, BATCH_SIZE, this->steps);
    this->steps += (this->ready.size() - oldSize) * STEPS_PER_BYTE;
}

std::optional<quint8> NZpaqBlock::ReadByte()
{
    std::optional<quint8> result;
    if(!this->model)
    {
        if(this->current == 0)
        {
            this->current = this->input->ReadBe32();
        }
        if(this->current > 0)
        {
            this->current--;
            result = this->input->ReadU8();
        }
        return result;
    }

    constexpr int BYTE_END = 256;
    if(!this->isStarted)
    {
        this->isStarted = true;
        if(this->current == 0)
        {
            this->current = this->input->ReadBe32();
        }
    }
    if(ReadBit(0) == 1)
    {
        if(this->current != 0)
        {
            ThrowDamaged();
        }
        return result;
    }
    int value = 1;
    while(value < BYTE_END)
    {
        const int bit = ReadBit(this->model->Predict() * 2 + 1);
        this->model->Update(bit);
        value = value * 2 + bit;
    }
    result = static_cast<quint8>(value - BYTE_END);
    return result;
}

int NZpaqBlock::ReadBit(int probability)
{
    constexpr quint32 TOP_BYTE = 1U << 24;
    if(this->current < this->low || this->current > this->high)
    {
        ThrowDamaged();
    }
    const quint32 middle = this->low + static_cast<quint32>(static_cast<quint64>(this->high - this->low) * static_cast<quint32>(probability) >> 16);
    const int bit = this->current <= middle ? 1 : 0;
    if(bit == 1)
    {
        this->high = middle;
    }
    else
    {
        this->low = middle + 1;
    }
    while((this->high ^ this->low) < TOP_BYTE)
    {
        this->high = this->high << 8 | 0xFF;
        this->low = std::max<quint32>(this->low << 8, 1);
        this->current = this->current << 8 | this->input->ReadU8();
    }
    return bit;
}

void NZpaqBlock::FinishSegment(quint8 mark)
{
    if(mark == END_WITH_HASH)
    {
        const QByteArray expected = this->input->ReadBytes(HASH_SIZE);
        if(this->isDataEnd && this->hash.result() != expected)
        {
            throw NArchiveError(NArchiveErrorKind::CHECKSUM);
        }
    }
    else if(mark != END_WITHOUT_HASH)
    {
        ThrowDamaged();
    }
    this->isSegmentEnd = true;
}

void NZpaqBlock::Skip()
{
    quint8 mark = 0;
    if(this->components.empty())
    {
        while(const quint32 size = this->input->ReadBe32())
        {
            this->input->Skip(size);
        }
        mark = this->input->ReadU8();
    }
    else
    {
        // The data ends with four zeros, which cannot be inside it.
        quint32 last = END_INPUT;
        while(last != 0)
        {
            last = last << 8 | this->input->ReadU8();
        }
        while(mark == 0) // there can be more than four
        {
            mark = this->input->ReadU8();
        }
    }
    FinishSegment(mark);
}

}
