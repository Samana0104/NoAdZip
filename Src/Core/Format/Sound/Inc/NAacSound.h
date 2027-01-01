#pragma once

#include "NAacSetup.h"
#include "NFileReader.h"
#include "NSoundFiles.h"

namespace NoAdZip
{

// Sound of AAC, which several kinds of files can hold
class NAacSound final
{
public:
    // What is played of all samples, in units of which the file has so many for a second
    struct NRange
    {
        quint32 units = 0;
        quint64 skip = 0;
        std::optional<quint64> count;
    };

    NAacSound() = delete;

    // packets: each one gives a block of samples
    [[nodiscard]] static NSound Make(const NFileReaderPtr& file, const NAacSetup& setup, std::vector<NExtent> packets, const NRange& range);
};

}
