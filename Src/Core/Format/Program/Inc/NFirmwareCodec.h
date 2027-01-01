#pragma once

#include "NFirmwareParts.h"
#include "NPackLevel.h"

namespace NoAdZip
{

// Unpacks and packs the sections of firmware. They are small enough to stay in memory.
class NFirmwareCodec final
{
public:
    NFirmwareCodec() = delete;

    // Throws NArchiveError.
    [[nodiscard]] static QByteArray Unpack(NFirmwareParts::NMethod method, const QByteArray& packed, quint64 maxSize);
    [[nodiscard]] static QByteArray Pack(NFirmwareParts::NMethod method, const QByteArray& data, NPackLevel level);
};

}
