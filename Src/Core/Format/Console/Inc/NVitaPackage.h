#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// Programs for the PlayStation Vita that are not from the shop. They are zip files with the extension .vpk, which the Source engine uses too.
class NVitaPackage final
{
public:
    NVitaPackage() = delete;

    // True if the files belong to a program for this console
    [[nodiscard]] static bool IsPackage(const QList<NPackItem>& files);
    // title and code: for the facts about the program, if they are not among the files. Without a code, it is made from the title.
    static void Write(const NPackJob& job, const QString& title, const QString& code, const NPackInput& input, NFileWriter& out);
};

}
