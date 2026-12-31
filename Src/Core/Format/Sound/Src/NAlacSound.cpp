#include "NAlacSound.h"

namespace NoAdZip
{

NSound NAlacSound::Make(const NFileReaderPtr& file, const NAlacBlock::NConfig& config, quint32 rate, std::vector<quint32> counts, std::vector<NExtent> packets)
{
    constexpr quint32 REAR_CENTER = 0x107;
    constexpr quint32 WIDE_FRONT = 0xFF;
    NSoundFormat format;
    format.rate = config.rate == 0 ? rate : config.rate;
    format.channels = config.channels;
    format.bits = config.bits;
    format.speakers = config.channels == 4 ? REAR_CENTER : config.channels == 8 ? WIDE_FRONT
                                                                                : 0;
    const quint64 total = std::accumulate(counts.begin(), counts.end(), quint64{ 0 });
    NSound sound{ format, total, [file, format, config, counts = std::move(counts), packets = std::move(packets)]
                  {
                      NSourcePtr source = NSoundFiles::OpenBlocks(format, counts, [file, config, packets](size_t index, NSampleSource::NSamples& out)
                                                                  {
                                                                      NAlacBlock::Unpack(file->ReadBlock(packets[index].offset, packets[index].size), config, out);
                                                                  });
                      return source;
                  },
                  0,
                  {},
                  {} };
    return sound;
}

}
