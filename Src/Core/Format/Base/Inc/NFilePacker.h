#pragma once

#include "NBlockEncoder.h"
#include "NFileWriter.h"
#include "NPackInput.h"

namespace NoAdZip
{

// Packs files one after another, on several threads. Each one is a stream of its own, as in the packs of most games.
// The functions run in the order of the files, on the thread that calls this.
class NFilePacker final
{
public:
    struct NPlace
    {
        quint64 offset = 0;
        quint64 size = 0; // as it is stored
        bool isPacked = false;
    };
    struct NFile
    {
        std::function<NBlockEncoderPtr()> makeEncoder;              // Without one, the file is stored.
        std::function<void(bool isPacked)> begin;                   // can write something before the data
        std::function<void(std::span<const quint8> original)> look; // sees the original data
        std::function<void(const NPlace& place)> end;
    };

    NFilePacker(const NPackInput& input, NFileWriter& out);

    // Files that hardly get smaller are stored. The item has to live until everything is finished.
    void Add(const NPackItem& item, NFile file);
    // Something between the files
    void AddStep(NOrderedPool::NStep step);
    void Finish();

    // Tries the start of the file. Music and films are packed already.
    [[nodiscard]] static bool CanShrink(const NPackInput& input, const NPackItem& item);

private:
    static constexpr quint64 MAX_SMALL_SIZE = 1024 * 1024; // packed as a whole, on one thread

    void AddStored(const NPackItem& item, NFile file);
    void AddSmall(const NPackItem& item, NFile file);
    void AddLarge(const NPackItem& item, NFile file);

    const NPackInput& input;
    NFileWriter& out;
    NOrderedPool pool;
};

}
