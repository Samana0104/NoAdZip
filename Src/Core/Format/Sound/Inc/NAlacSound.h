#pragma once

#include "NAlacBlock.h"
#include "NFileReader.h"
#include "NSoundFiles.h"

namespace NoAdZip
{

// Makes sound from the packets of the Apple Lossless Audio Codec, wherever a file stores them.
class NAlacSound final
{
public:
    NAlacSound() = delete;

    // rate: if the settings have none. counts: the samples of each packet, for one channel
    [[nodiscard]] static NSound Make(const NFileReaderPtr& file, const NAlacBlock::NConfig& config, quint32 rate, std::vector<quint32> counts, std::vector<NExtent> packets);
};

}
