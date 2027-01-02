#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// Makes a disk of the first Macs (MFS). It has no folders. The resources of a file come from the "._" file next to it.
class NMfsBuilder final
{
public:
    NMfsBuilder(const NPackJob& job, const NPackInput& input, NFileWriter& out);

    void Write();
    [[nodiscard]] QByteArray Make() const;

private:
    const NPackJob& job;
    const NPackInput& input;
    NFileWriter& out;
};

}
