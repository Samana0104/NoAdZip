#include "NXzDecoder.h"

#include "NBranchDecoder.h"
#include "NCrc32.h"
#include "NCrc64.h"
#include "NDeltaDecoder.h"
#include "NLzma2Decoder.h"

namespace NoAdZip
{

namespace
{

constexpr size_t ALIGNMENT = 4;
constexpr int MAX_FILTERS = 4;
constexpr quint64 FILTER_DELTA = 0x03;
constexpr quint64 FILTER_LZMA2 = 0x21;
// The number of bytes of each kind of checksum
constexpr std::array<quint8, 16> CHECK_SIZES{ 0, 4, 4, 4, 8, 8, 8, 16, 16, 16, 32, 32, 32, 64, 64, 64 };

quint32 GetCrc(const QByteArray& data)
{
    const quint32 crc = NCrc32::Update(0, reinterpret_cast<const quint8*>(data.constData()), static_cast<size_t>(data.size()));
    return crc;
}

// Numbers are stored with 7 bits in each byte. nextByte returns the next byte.
template <typename TReader>
quint64 ReadPackedNumber(TReader&& nextByte)
{
    constexpr unsigned MAX_SHIFT = 56;
    quint64 value = 0;
    unsigned shift = 0;
    quint8 byte = 0x80;
    while((byte & 0x80) != 0)
    {
        if(shift > MAX_SHIFT)
        {
            ThrowDamaged();
        }
        byte = nextByte();
        value |= static_cast<quint64>(byte & 0x7F) << shift;
        shift += 7;
    }
    return value;
}

std::optional<NBranchKind> GetBranchKind(quint64 filterId)
{
    std::optional<NBranchKind> kind;
    switch(filterId)
    {
    case 0x04:
        kind = NBranchKind::X86;
        break;
    case 0x05:
        kind = NBranchKind::POWERPC;
        break;
    case 0x06:
        kind = NBranchKind::IA64;
        break;
    case 0x07:
        kind = NBranchKind::ARM;
        break;
    case 0x08:
        kind = NBranchKind::ARM_THUMB;
        break;
    case 0x09:
        kind = NBranchKind::SPARC;
        break;
    case 0x0A:
        kind = NBranchKind::ARM64;
        break;
    case 0x0B:
        kind = NBranchKind::RISCV;
        break;
    default:
        break;
    }
    return kind;
}

}

NXzDecoder::NXzDecoder(NInputPtr input)
    : input(std::move(input))
{
}

NXzDecoder::NXzDecoder(NInputPtr input, const QByteArray& flags)
    : input(std::move(input))
    , isInStream(true)
    , isSingleBlock(true)
{
    SetFlags(flags);
}

QByteArray NXzDecoder::GetMagic()
{
    return QByteArray("\xFD\x37\x7A\x58\x5A\x00", 6);
}

quint64 NXzDecoder::ReadNumber(NByteParser& parser)
{
    const quint64 value = ReadPackedNumber([&parser]
                                           {
                                               return parser.ReadU8();
                                           });
    return value;
}

void NXzDecoder::SetFlags(const QByteArray& flags)
{
    this->streamFlags = flags;
    const quint8 kind = static_cast<quint8>(flags.at(1));
    if(flags.at(0) != 0 || kind >= CHECK_SIZES.size())
    {
        ThrowUnsupported(QStringLiteral("xz"));
    }
    this->checkKind = static_cast<NCheckKind>(kind);
    this->checkSize = CHECK_SIZES[kind];
}

bool NXzDecoder::StartStream()
{
    // Streams can be separated by zero bytes.
    while(!this->isFirstStream && !this->input->IsAtEnd() && *this->input->pos == 0)
    {
        this->input->pos++;
    }
    if(!this->isFirstStream && this->input->IsAtEnd())
    {
        return false;
    }
    const QByteArray magic = GetMagic();
    if(this->input->ReadBytes(static_cast<size_t>(magic.size())) != magic)
    {
        ThrowDamaged();
    }
    const QByteArray flags = this->input->ReadBytes(2);
    if(this->input->ReadLe32() != GetCrc(flags))
    {
        ThrowDamaged();
    }
    SetFlags(flags);
    this->blockCount = 0;
    this->isFirstStream = false;
    return true;
}

bool NXzDecoder::StartBlock()
{
    const quint8 sizeCode = this->input->ReadU8();
    if(sizeCode == 0)
    {
        return false;
    }

    QByteArray header(1, static_cast<char>(sizeCode));
    header += this->input->ReadBytes(size_t{ sizeCode } * ALIGNMENT - 1);
    if(this->input->ReadLe32() != GetCrc(header))
    {
        ThrowDamaged();
    }
    NByteParser parser(header);
    parser.Skip(1);
    const auto nextByte = [&parser]
    {
        return parser.ReadU8();
    };
    const quint8 flags = parser.ReadU8();
    this->expectedPackedSize.reset();
    this->expectedSize.reset();
    if((flags & 0x3C) != 0)
    {
        ThrowUnsupported(QStringLiteral("xz"));
    }
    if((flags & 0x40) != 0)
    {
        this->expectedPackedSize = ReadPackedNumber(nextByte);
    }
    if((flags & 0x80) != 0)
    {
        this->expectedSize = ReadPackedNumber(nextByte);
    }

    struct NFilter
    {
        quint64 id = 0;
        QByteArray props;
    };
    std::vector<NFilter> filters((flags & 3) + size_t{ 1 });
    static_assert(MAX_FILTERS == 4);
    for(NFilter& filter : filters)
    {
        filter.id = ReadPackedNumber(nextByte);
        filter.props = parser.ReadBytes(ReadPackedNumber(nextByte));
    }

    // The last filter is the packer, the others were applied before it.
    if(filters.back().id != FILTER_LZMA2)
    {
        ThrowUnsupported(QStringLiteral("xz filter %1").arg(filters.back().id, 0, 16));
    }
    if(filters.back().props.size() != 1)
    {
        ThrowDamaged();
    }
    quint32 dictionarySize = NLzma2Decoder::GetDictionarySize(static_cast<quint8>(filters.back().props.at(0)));
    if(this->expectedSize)
    {
        dictionarySize = static_cast<quint32>(std::min<quint64>(dictionarySize, *this->expectedSize));
    }
    NSourcePtr source = std::make_unique<NLzma2Decoder>(this->input, dictionarySize);
    for(size_t index = filters.size() - 1; index > 0; index--)
    {
        const NFilter& filter = filters[index - 1];
        NByteParser props(filter.props);
        const std::optional<NBranchKind> branchKind = GetBranchKind(filter.id);
        if(filter.id == FILTER_DELTA)
        {
            source = std::make_unique<NDeltaDecoder>(std::move(source), props.ReadU8() + 1U);
        }
        else if(branchKind)
        {
            const quint32 startOffset = filter.props.isEmpty() ? 0 : props.ReadLe32();
            source = std::make_unique<NBranchDecoder>(std::move(source), *branchKind, startOffset);
        }
        else
        {
            ThrowUnsupported(QStringLiteral("xz filter %1").arg(filter.id, 0, 16));
        }
    }

    this->block = std::move(source);
    this->blockStart = this->input->GetOffset();
    this->blockSize = 0;
    this->crc = 0;
    this->sha256.reset();
    return true;
}

void NXzDecoder::FinishBlock()
{
    const quint64 packedSize = this->input->GetOffset() - this->blockStart;
    if((this->expectedPackedSize && *this->expectedPackedSize != packedSize) || (this->expectedSize && *this->expectedSize != this->blockSize))
    {
        ThrowDamaged();
    }
    this->input->Skip((0 - packedSize) % ALIGNMENT);

    const QByteArray expected = this->input->ReadBytes(this->checkSize);
    QByteArray actual = expected; // checksums that this app does not know
    switch(this->checkKind)
    {
    case NCheckKind::CRC32:
        qToLittleEndian(static_cast<quint32>(this->crc), actual.data());
        break;
    case NCheckKind::CRC64:
        qToLittleEndian(this->crc, actual.data());
        break;
    case NCheckKind::SHA256:
        actual = this->sha256.result();
        break;
    case NCheckKind::NONE:
        break;
    }
    if(actual != expected)
    {
        throw NArchiveError(NArchiveErrorKind::CHECKSUM);
    }
    this->block.reset();
    this->blockCount++;
}

void NXzDecoder::FinishStream()
{
    // The index repeats the sizes of the blocks. They were already checked, so only the number of blocks matters.
    quint32 indexCrc = NCrc32::Update(0, reinterpret_cast<const quint8*>("\0"), 1);
    quint64 indexSize = 1;
    const auto nextByte = [this, &indexCrc, &indexSize]
    {
        const quint8 byte = this->input->ReadU8();
        indexCrc = NCrc32::Update(indexCrc, &byte, 1);
        indexSize++;
        return byte;
    };
    if(ReadPackedNumber(nextByte) != this->blockCount)
    {
        ThrowDamaged();
    }
    for(quint64 index = 0; index < this->blockCount; index++)
    {
        static_cast<void>(ReadPackedNumber(nextByte));
        static_cast<void>(ReadPackedNumber(nextByte));
    }
    while(indexSize % ALIGNMENT != 0)
    {
        if(nextByte() != 0)
        {
            ThrowDamaged();
        }
    }
    if(this->input->ReadLe32() != indexCrc)
    {
        ThrowDamaged();
    }

    const quint32 footerCrc = this->input->ReadLe32();
    const QByteArray footer = this->input->ReadBytes(sizeof(quint32) + 2);
    if(footerCrc != GetCrc(footer) || footer.last(2) != this->streamFlags || this->input->ReadBytes(2) != QByteArrayView("YZ"))
    {
        ThrowDamaged();
    }
}

void NXzDecoder::UpdateCheck(const quint8* data, size_t size)
{
    this->blockSize += size;
    switch(this->checkKind)
    {
    case NCheckKind::CRC32:
        this->crc = NCrc32::Update(static_cast<quint32>(this->crc), data, size);
        break;
    case NCheckKind::CRC64:
        this->crc = NCrc64::Update(this->crc, data, size);
        break;
    case NCheckKind::SHA256:
        this->sha256.addData(QByteArrayView(data, static_cast<qsizetype>(size)));
        break;
    case NCheckKind::NONE:
        break;
    }
}

size_t NXzDecoder::Read(quint8* out, size_t size)
{
    size_t count = 0;
    while(count == 0 && !this->isFinished)
    {
        if(!this->isInStream)
        {
            this->isInStream = StartStream();
            this->isFinished = !this->isInStream;
        }
        else if(!this->block)
        {
            if(!StartBlock())
            {
                FinishStream();
                this->isInStream = false;
            }
        }
        else
        {
            count = this->block->Read(out, size);
            if(count == 0)
            {
                FinishBlock();
                this->isFinished = this->isSingleBlock;
            }
        }
    }
    if(count > 0)
    {
        UpdateCheck(out, count);
    }
    return count;
}

}
