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
};

}
