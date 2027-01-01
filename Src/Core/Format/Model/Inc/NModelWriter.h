#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// The parent of all writers of 3D models. They take what NModelInput reads.
class NModelWriter : public NArchiveWriter
{
public:
    [[nodiscard]] QList<NPackSlot> GetSlots(const QString& suffix) const override;
};

}
