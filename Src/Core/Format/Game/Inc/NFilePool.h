#pragma once

#include "NPackInput.h"

namespace NoAdZip
{

// Packs whole files on several threads, for games that keep each file in one block.
class NFilePool final
{
public:
    NFilePool() = delete;

    // Runs on several threads. An empty result stands for a file that does not get smaller.
    using NPack = std::function<std::vector<quint8>(std::span<const quint8> data)>;
    // Gets the files in their order. packed is empty if the file has to be stored as it is.
    using NUse = std::function<void(const NPackItem& file, std::span<const quint8> packed)>;

    static void Run(const QList<NPackItem>& files, const NPackInput& input, const NPack& pack, const NUse& use);
};

}
