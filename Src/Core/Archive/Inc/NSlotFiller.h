#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// Finds the places of files in a new archive by their names. A folder that this app has unpacked fills all of them again.
class NSlotFiller final
{
public:
    NSlotFiller() = delete;

    // Sets the slot of all items that have none, and drops folders where only files are wanted.
    // Returns the paths of the files that have no place. They stay without a slot.
    [[nodiscard]] static QStringList Fill(const QList<NPackSlot>& places, QList<NPackItem>& items);
    // Throws EMPTY_SLOT if something is missing.
    static void CheckRequired(const QList<NPackSlot>& places, const NPackJob& job);

private:
    [[nodiscard]] static bool IsMatch(const NPackSlot& place, const NPackItem& item);
    // Sorts the items at these places, so that "track-10" comes after "track-9". The others stay where they are.
    static void SortByName(QList<NPackItem>& items, std::vector<qsizetype> places);
};

}
