#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// Packs of Chromium. The names of the files are numbers, as in the packs that were unpacked here.
class NChromiumWriter final
{
public:
    NChromiumWriter() = delete;

    static void WritePak(const NPackJob& job, const NPackInput& input, NFileWriter& out);
};

}
