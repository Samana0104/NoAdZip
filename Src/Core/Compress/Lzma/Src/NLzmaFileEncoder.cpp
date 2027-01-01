#include "NLzmaFileEncoder.h"

#include "NArchiveError.h"
#include "NByteBuilder.h"

namespace NoAdZip
{

NLzmaFileEncoder::NLzmaFileEncoder(NPackLevel level)
    : settings(NLzmaPacker::GetSettings(level))
{
}

size_t NLzmaFileEncoder::GetBlockSize() const
{
    return 1024 * 1024;
}

NOrderedPool::NStep NLzmaFileEncoder::Encode(std::span<const quint8> data, [[maybe_unused]] size_t historySize, [[maybe_unused]] bool isLast, [[maybe_unused]] NByteSink& sink)
{
    return [this, data]
    {
        if(this->all.size() + data.size() > MAX_SIZE)
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
        this->all.insert(this->all.end(), data.begin(), data.end());
    };
}

void NLzmaFileEncoder::Finish(NByteSink& sink)
{
    NByteBuilder header;
    header.AddU8(this->settings.props.ToByte());
    header.AddLe(this->settings.dictionarySize);
    header.AddLe(static_cast<quint64>(this->all.size()));
    sink.Write(header.GetBytes());
    const std::vector<quint8> packed = NLzmaPacker(this->all, this->settings, this->monitor).PackLzma(false);
    sink.Write(packed);
}

}
