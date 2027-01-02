#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// Data for the ICU library. All files are in one folder, whose name tells the version, such as icudt74l.
class NIcuWriter final
{
public:
    NIcuWriter() = delete;

    static void WriteDat(const NPackJob& job, const NPackInput& input, NFileWriter& out);
};

}
