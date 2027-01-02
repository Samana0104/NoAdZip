#include "NFilePacker.h"

#include "NDeflateEncoder.h"
#include "NParallelEncoder.h"
#include "NWatchSink.h"

namespace NoAdZip
{

namespace
{

void Begin(const NFilePacker::NFile& file, bool isPacked)
{
    if(file.begin)
    {
        file.begin(isPacked);
    }
}

void Look(const NFilePacker::NFile& file, std::span<const quint8> data)
{
    if(file.look && !data.empty())
    {
        file.look(data);
    }
}

class NLookSource final : public NByteSource
{
public:
    NLookSource(NSourcePtr source, const NFilePacker::NFile& file)
        : source(std::move(source))
        , file(file)
    {
    }

    [[nodiscard]] size_t Read(quint8* out, size_t size) override
    {
        const size_t count = this->source->Read(out, size);
        Look(this->file, std::span<const quint8>(out, count));
        return count;
    }

private:
    NSourcePtr source;
    const NFilePacker::NFile& file;
};

}

NFilePacker::NFilePacker(const NPackInput& input, NFileWriter& out)
    : input(input)
    , out(out)
    , pool(std::max(1U, std::thread::hardware_concurrency()))
{
}

void NFilePacker::Add(const NPackItem& item, NFile file)
{
    if(!file.makeEncoder || item.size == 0)
    {
        AddStored(item, std::move(file));
    }
    else if(item.size <= MAX_SMALL_SIZE)
    {
        AddSmall(item, std::move(file));
    }
    else if(CanShrink(this->input, item))
    {
        AddLarge(item, std::move(file));
    }
    else
    {
        AddStored(item, std::move(file));
    }
}

void NFilePacker::AddStep(NOrderedPool::NStep step)
{
    this->pool.AddStep(std::move(step));
}

void NFilePacker::Finish()
{
    this->pool.Finish();
}

void NFilePacker::AddStored(const NPackItem& item, NFile file)
{
    this->pool.AddStep([this, &item, file = std::move(file)]
                       {
                           Begin(file, false);
                           const quint64 offset = this->out.GetPos();
                           NWatchSink sink(this->out, [&file](std::span<const quint8> data)
                                           {
                                               Look(file, data);
                                           });
                           this->input.Copy(item, sink);
                           file.end({ offset, this->out.GetPos() - offset, false });
                       });
}

void NFilePacker::AddSmall(const NPackItem& item, NFile file)
{
    const auto data = std::make_shared<const QByteArray>(this->input.Read(item));
    this->pool.Add([this, data, file = std::move(file)]
                   {
                       const std::span<const quint8> original(reinterpret_cast<const quint8*>(data->constData()), static_cast<size_t>(data->size()));
                       const NBlockEncoderPtr encoder = file.makeEncoder();
                       std::vector<quint8> packed = NParallelEncoder::Pack(original, *encoder);
                       return [this, data, original, file, packed = std::move(packed)]
                       {
                           const bool isPacked = packed.size() < original.size();
                           Begin(file, isPacked);
                           Look(file, original);
                           const quint64 offset = this->out.GetPos();
                           this->out.Write(isPacked ? std::span<const quint8>(packed) : original);
                           file.end({ offset, this->out.GetPos() - offset, isPacked });
                       };
                   });
}

void NFilePacker::AddLarge(const NPackItem& item, NFile file)
{
    struct NState
    {
        NFile file;
        NBlockEncoderPtr encoder;
        quint64 offset = 0;
    };
    const auto state = std::make_shared<NState>();
    state->file = std::move(file);
    state->encoder = state->file.makeEncoder();
    state->encoder->SetMonitor(this->input.GetMonitor());
    this->pool.AddStep([this, state]
                       {
                           Begin(state->file, true);
                           state->offset = this->out.GetPos();
                       });
    NLookSource source(this->input.Open(item), state->file);
    NParallelEncoder::Add(source, *state->encoder, this->out, this->pool);
    this->pool.AddStep([this, state]
                       {
                           state->file.end({ state->offset, this->out.GetPos() - state->offset, true });
                       });
}

bool NFilePacker::CanShrink(const NPackInput& input, const NPackItem& item)
{
    constexpr size_t SAMPLE_SIZE = 64 * 1024;
    std::vector<quint8> sample(static_cast<size_t>(std::min<quint64>(SAMPLE_SIZE, item.size)));
    input.Open(item)->ReadExact(sample.data(), sample.size());
    const std::vector<quint8> packed = NDeflateEncoder::Pack(sample, 0, true, NPackLevel::FAST);
    const bool canShrink = packed.size() < sample.size() - sample.size() / 32;
    return canShrink;
}

}
