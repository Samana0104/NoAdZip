#include "NLzipDecoder.h"

#include "NCrc32.h"

namespace NoAdZip
{

namespace
{

constexpr quint8 VERSION = 1;
constexpr unsigned MIN_SIZE_BITS = 12;
constexpr unsigned MAX_SIZE_BITS = 29;

}

NLzipDecoder::NLzipDecoder(NInputPtr input)
    : input(std::move(input))
{
}

bool NLzipDecoder::StartMember()
{
    this->input->Fill();
    const bool isMember = this->input->end - this->input->pos >= static_cast<ptrdiff_t>(sizeof(MAGIC)) && qFromLittleEndian<quint32>(this->input->pos) == MAGIC;
    if(!isMember)
    {
        if(this->isFirstMember)
        {
            ThrowDamaged();
        }
        return false;
    }
    this->memberStart = this->input->GetOffset();
    this->input->Skip(sizeof(MAGIC));
    if(this->input->ReadU8() != VERSION)
    {
        ThrowUnsupported(QStringLiteral("lzip"));
    }
    const quint8 sizeCode = this->input->ReadU8();
    const unsigned sizeBits = sizeCode & 0x1F;
    if(sizeBits < MIN_SIZE_BITS || sizeBits > MAX_SIZE_BITS)
    {
        ThrowDamaged();
    }
    const quint32 baseSize = 1U << sizeBits;
    this->lzma = std::make_unique<NLzmaDecoder>(this->input, NLzmaProps{}, baseSize - baseSize / 16 * (sizeCode >> 5), std::nullopt);
    this->crc = 0;
    this->size = 0;
    this->isFirstMember = false;
    return true;
}

void NLzipDecoder::FinishMember()
{
    const quint32 expectedCrc = this->input->ReadLe32();
    const quint64 expectedSize = this->input->ReadLe64();
    const quint64 memberSize = this->input->ReadLe64();
    if(expectedCrc != this->crc || expectedSize != this->size || memberSize != this->input->GetOffset() - this->memberStart)
    {
        throw NArchiveError(NArchiveErrorKind::CHECKSUM);
    }
    this->lzma.reset();
}

size_t NLzipDecoder::Read(quint8* out, size_t size)
{
    size_t count = 0;
    while(count == 0 && !this->isFinished)
    {
        if(!this->lzma)
        {
            this->isFinished = !StartMember();
            continue;
        }
        count = this->lzma->Read(out, size);
        if(count == 0)
        {
            FinishMember();
        }
    }
    this->crc = NCrc32::Update(this->crc, out, count);
    this->size += count;
    return count;
}

}
