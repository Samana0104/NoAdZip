#pragma once

#include <QStringList>

namespace NoAdZip
{

enum class NSlotKind
{
    FILES, // any number of files, also in folders
    ONE_FILE,
    ONE_TEXT,
    CHOICE // one of several words
};

// A place in a new file that the user fills, such as the cover of an album. A window can show the places of any format.
struct NPackSlot
{
    QString key; // The text for the user is Text("slot." + key).
    NSlotKind kind = NSlotKind::FILES;
    QStringList patterns; // which names belong here, with * and ?, and with / at the start only outside of folders. Empty: whatever no other place takes
    bool isRequired = false;
    QStringList choices; // of CHOICE
    QString value;       // what texts and choices start with

    static constexpr QLatin1StringView MAIN{ "files" }; // the key for formats that take any files

    [[nodiscard]] bool IsForFiles() const
    {
        return this->kind == NSlotKind::FILES || this->kind == NSlotKind::ONE_FILE;
    }
};

}
