#pragma once

#include "NPackLayout.h"

namespace NoAdZip
{

// The files of a 3DS program (RomFS)
class NRomFsBuilder final
{
public:
    NRomFsBuilder() = delete;

    // Only the folders and files, as in programs for the Homebrew Launcher.
    [[nodiscard]] static NPackLayout MakeTree(const QList<NPackItem>& items);

    struct NHashed
    {
        NPackLayout layout;
        QByteArray head; // the first part, whose hash is in the header of the program
    };
    // With hashes of everything. This reads all files.
    [[nodiscard]] static NHashed Make(const QList<NPackItem>& items, const NPackInput& input);

    // Reads a part of a layout to get its hash, which is not counted as progress.
    [[nodiscard]] static QByteArray Hash(const NPackLayout& layout, const NPackInput& input);
};

}
