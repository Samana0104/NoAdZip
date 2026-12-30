#pragma once

#include "NByteSource.h"
#include "NPpmd8Model.h"
#include "NPpmdCarrylessRange.h"

namespace NoAdZip
{

// PPMd data in zip archives. It starts with two bytes of settings.
class NPpmd8Decoder final : public NByteSource
{
public:
    NPpmd8Decoder(NInputPtr input, quint64 size);

    [[nodiscard]] size_t Read(quint8* out, size_t size) override;

private:
    void Start();

    NInputPtr input;
    NPpmd8Model model;
    NPpmdCarrylessRange range;
    quint64 leftSize;
    bool isStarted = false;
};

}
