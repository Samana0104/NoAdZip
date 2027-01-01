#pragma once

#include <QtTypes>

namespace NoAdZip
{

class NSystemMemory final
{
public:
    NSystemMemory() = delete;

    // The memory of the computer in bytes
    [[nodiscard]] static quint64 GetSize();
    // The level 3 cache of all processors in bytes. A usual size if the system does not tell.
    [[nodiscard]] static quint64 GetCacheSize();
};

}
