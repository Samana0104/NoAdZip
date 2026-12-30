#pragma once

#include "NByteSource.h"
#include "NFileReader.h"

namespace NoAdZip
{

// Reads one or more pieces of the archive file as one stream.
class NFileSource final : public NByteSource
{
public:
    NFileSource(NFileReaderPtr file, quint64 offset, quint64 size);
    NFileSource(NFileReaderPtr file, std::vector<NExtent> extents);

    [[nodiscard]] size_t Read(quint8* out, size_t size) override;
    void Skip(quint64 size) override;
    [[nodiscard]] bool IsReady() const override;

private:
    NFileReaderPtr file;
    std::vector<NExtent> extents; // what is left to read
    size_t index = 0;
};

}
