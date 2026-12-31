#pragma once

#include "NByteSource.h"
#include "NPpmd7Model.h"
#include "NPpmd7zRange.h"

namespace NoAdZip
{

// PPMd data in 7z archives
class NPpmd7Decoder final : public NByteSource
{
public:
    NPpmd7Decoder(NInputPtr input, quint32 order, quint32 memorySize, quint64 size);

    [[nodiscard]] size_t Read(quint8* out, size_t size) override;

private:
    NInputPtr input;
    NPpmd7Model model;
    NPpmd7zRange range;
    quint64 leftSize;
    bool isStarted = false;
};

}
