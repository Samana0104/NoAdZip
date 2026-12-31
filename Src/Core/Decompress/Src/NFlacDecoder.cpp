#include "NFlacDecoder.h"

#include "NArchiveError.h"
#include "NFuzzMode.h"

namespace NoAdZip
{

namespace
{

[[nodiscard]] consteval std::array<quint16, 256> MakeCrcTable()
{
    constexpr quint16 POLYNOMIAL = 0x8005;
    std::array<quint16, 256> table{};
    for(size_t index = 0; index < table.size(); index++)
    {
        quint16 crc = static_cast<quint16>(index << 8);
        for(int bit = 0; bit < 8; bit++)
        {
            crc = static_cast<quint16>((crc & 0x8000) != 0 ? crc << 1 ^ POLYNOMIAL : crc << 1);
        }
        table[index] = crc;
    }
    return table;
}

[[nodiscard]] quint16 GetCrc(std::span<const quint8> data)
{
    static constexpr std::array<quint16, 256> TABLE = MakeCrcTable();
    quint16 crc = 0;
    for(const quint8 value : data)
    {
        crc = static_cast<quint16>(crc << 8 ^ TABLE[(crc >> 8 ^ value) & 0xFF]);
    }
    return crc;
}

}

class NFlacDecoder::NKeptSource final : public NByteSource
{
public:
    explicit NKeptSource(NSourcePtr source)
        : source(std::move(source))
    {
    }

    [[nodiscard]] size_t Read(quint8* out, size_t size) override
    {
        const size_t count = this->source->Read(out, size);
        this->bytes.insert(this->bytes.end(), out, out + count);
        return count;
    }

    // The bytes between two positions in the stream
    [[nodiscard]] std::span<const quint8> Get(quint64 start, quint64 end) const
    {
        const std::span<const quint8> part = std::span(this->bytes).subspan(static_cast<size_t>(start - this->offset), static_cast<size_t>(end - start));
        return part;
    }

    // Forgets what comes before this position.
    void Drop(quint64 end)
    {
        constexpr quint64 MIN_SIZE = 256 * 1024;
        if(end - this->offset >= MIN_SIZE)
        {
            this->bytes.erase(this->bytes.begin(), this->bytes.begin() + static_cast<ptrdiff_t>(end - this->offset));
            this->offset = end;
        }
    }

private:
    NSourcePtr source;
    std::vector<quint8> bytes;
    quint64 offset = 0; // of the first byte that is still there
};

NFlacDecoder::NFlacDecoder(NSourcePtr source, const NSoundFormat& format, std::optional<quint64> count)
    : NSampleSource(format)
    , kept(nullptr)
    , input([this, &source]
            {
                auto wrapped = std::make_unique<NKeptSource>(std::move(source));
                this->kept = wrapped.get();
                NInputPtr made = MakeInput(std::move(wrapped));
                return made;
            }())
    , bits(*this->input)
    , count(count)
{
}

void NFlacDecoder::ReadSamples(NSamples& samples)
{
    if(this->count ? *this->count == 0 : this->input->IsAtEnd())
    {
        return;
    }
    const quint64 start = this->input->GetOffset();
    const std::optional<NFlacFrame::NHead> head = NFlacFrame::ReadHead(this->bits);
    if(!head || head->channels != this->format.channels || (head->bits != 0 && head->bits != this->format.bits))
    {
        ThrowDamaged();
    }
    this->frame.ReadBody(this->bits, *head, this->format.bits, samples);
    const quint64 end = this->input->GetOffset();
    const quint32 expected = this->bits.Read(16);
    this->bits.AlignToByte();
    if(GetCrc(this->kept->Get(start, end)) != expected && !IS_FUZZING)
    {
        throw NArchiveError(NArchiveErrorKind::CHECKSUM);
    }
    this->kept->Drop(end);
    if(this->count)
    {
        const quint64 used = std::min<quint64>(head->count, *this->count);
        samples.resize(static_cast<size_t>(used * head->channels));
        *this->count -= used;
    }
}

}
