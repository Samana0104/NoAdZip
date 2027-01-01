#include "NZstdDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 SKIPPABLE_MAGIC = 0x184D2A50; // the lowest 4 bits can have any value
constexpr quint32 SKIPPABLE_MASK = 0xFFFFFFF0;
constexpr size_t MIN_HISTORY = 1024;
constexpr size_t MAX_AHEAD = 32; // blocks
constexpr NZstdBlock::NOffsets FIRST_OFFSETS{ 1, 4, 8 };

}

NZstdDecoder::NZstdDecoder(NInputPtr input, bool hasHelpers)
    : NWindowDecoder(MIN_HISTORY, NZstdBlock::MAX_SIZE)
    , input(std::move(input))
    , steps(hasHelpers ? MAX_AHEAD : 0)
{
}

bool NZstdDecoder::ReadFrameHeader()
{
    quint32 magic = 0;
    while(true)
    {
        if(this->input->IsAtEnd())
        {
            if(this->isFirstFrame)
            {
                ThrowDamaged();
            }
            return false;
        }
        magic = this->input->ReadLe32();
        if((magic & SKIPPABLE_MASK) != SKIPPABLE_MAGIC)
        {
            break;
        }
        this->input->Skip(this->input->ReadLe32());
        this->isFirstFrame = false;
    }
    if(magic != MAGIC)
    {
        if(this->isFirstFrame)
        {
            ThrowDamaged();
        }
        return false; // something else after the last frame
    }

    const quint8 descriptor = this->input->ReadU8();
    const bool isSingleSegment = (descriptor & 0x20) != 0;
    if((descriptor & 0x08) != 0)
    {
        ThrowUnsupported(QStringLiteral("Zstandard"));
    }
    this->hasChecksum = (descriptor & 0x04) != 0;

    quint64 windowSize = 0;
    if(!isSingleSegment)
    {
        const quint8 windowCode = this->input->ReadU8();
        const quint64 windowBase = 1ULL << (10 + (windowCode >> 3));
        windowSize = windowBase + windowBase / 8 * (windowCode & 7);
    }
    const quint32 idSizeCode = descriptor & 3;
    quint32 dictionaryId = 0;
    switch(idSizeCode)
    {
    case 1:
        dictionaryId = this->input->ReadU8();
        break;
    case 2:
        dictionaryId = this->input->ReadLe16();
        break;
    case 3:
        dictionaryId = this->input->ReadLe32();
        break;
    default:
        break;
    }
    if(dictionaryId != 0)
    {
        ThrowUnsupported(QStringLiteral("Zstandard dictionary"));
    }
    quint64 contentSize = 0;
    switch(descriptor >> 6)
    {
    case 0:
        contentSize = isSingleSegment ? this->input->ReadU8() : 0;
        break;
    case 1:
        contentSize = this->input->ReadLe16() + 256U;
        break;
    case 2:
        contentSize = this->input->ReadLe32();
        break;
    default:
        contentSize = this->input->ReadLe64();
        break;
    }
    if(isSingleSegment)
    {
        windowSize = contentSize;
    }

    this->maxBlockSize = static_cast<size_t>(std::min<quint64>(windowSize, NZstdBlock::MAX_SIZE));
    this->tables = {};
    this->isFirstFrame = false;
    this->isInFrame = true;
    AddStep([this, windowSize]
            {
                ResetWindow(std::max<quint64>(windowSize, MIN_HISTORY), NZstdBlock::MAX_SIZE);
                this->contentHash.Reset();
                this->repeatOffsets = FIRST_OFFSETS;
            });
    return true;
}

void NZstdDecoder::AddStep(NStep step)
{
    this->steps.Add([step = std::move(step)]
                    {
                        return step;
                    });
}

void NZstdDecoder::AddBlock()
{
    std::shared_ptr<NZstdBlock> block;
    if(this->freeBlocks.empty())
    {
        block = std::make_shared<NZstdBlock>();
    }
    else
    {
        block = std::move(this->freeBlocks.back());
        this->freeBlocks.pop_back();
    }
    block->Read(*this->input, this->maxBlockSize, this->tables);
    const bool isLast = block->IsLast();
    this->steps.Add([this, block, needsHash = this->hasChecksum]
                    {
                        block->Unpack();
                        return NStep([this, block, needsHash]
                                     {
                                         quint8* const out = this->window + this->writePos;
                                         const size_t size = block->Write(this->window, out, this->repeatOffsets);
                                         this->writePos += size;
                                         if(needsHash)
                                         {
                                             this->contentHash.Update(out, size);
                                         }
                                         this->freeBlocks.push_back(block);
                                     });
                    });
    if(isLast)
    {
        this->isInFrame = false;
        if(this->hasChecksum)
        {
            AddStep([this, checksum = this->input->ReadLe32()]
                    {
                        if(checksum != static_cast<quint32>(this->contentHash.GetResult()))
                        {
                            throw NArchiveError(NArchiveErrorKind::CHECKSUM);
                        }
                    });
        }
    }
}

void NZstdDecoder::ReadNext()
{
    try
    {
        if(this->isInFrame)
        {
            AddBlock();
        }
        else
        {
            this->isInputEnd = !ReadFrameHeader();
        }
    }
    catch(...)
    {
        // The data before this place is still good.
        this->isInputEnd = true;
        AddStep([error = std::current_exception()]
                {
                    std::rethrow_exception(error);
                });
    }
}

void NZstdDecoder::Decode()
{
    while(!this->isInputEnd && this->steps.HasRoom())
    {
        ReadNext();
    }
    if(this->steps.IsEmpty())
    {
        this->isFinished = true;
        return;
    }
    const NStep step = this->steps.TakeFirst();
    step();
}

}
