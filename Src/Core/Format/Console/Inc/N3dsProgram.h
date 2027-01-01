#pragma once

#include "NArchiveWriter.h"
#include "NPackLayout.h"

namespace NoAdZip
{

// Makes a program or a manual of the 3DS (NCCH) from the parts that our reader gives. Nothing is encrypted, and the signature
// cannot be right, so only emulators and changed consoles accept it.
class N3dsProgram final
{
public:
    N3dsProgram() = delete;

    struct NParts
    {
        std::optional<NPackItem> header;
        std::optional<NPackItem> extendedHeader; // Only programs have one.
        std::optional<NPackItem> libraries;
        std::optional<NPackItem> logo;
        std::optional<NPackItem> program;
        std::optional<NPackItem> icon;
        std::optional<NPackItem> banner;
        QList<NPackItem> files;
        QByteArray productCode; // if there is no header
    };
    struct NContent
    {
        NPackLayout layout;
        QByteArray header;         // the first bytes of the layout
        QByteArray extendedHeader; // may be empty
        QByteArray icon;           // may be empty
        quint64 programId = 0;
    };

    // folder: where the parts are if the file has several contents, such as a manual
    [[nodiscard]] static QList<NPackSlot> GetSlots(const QString& folder, bool needsProgram);
    // other folders: stand for more contents, so their files do not belong to the program
    [[nodiscard]] static NParts GetParts(const NPackJob& job, const QString& folder, const QStringList& otherFolders);
    // The parts that have no places of their own, because they are in a folder for another content
    [[nodiscard]] static NParts GetFolderParts(const NPackJob& job, const QString& folder);
    [[nodiscard]] static NContent Make(const NParts& parts, const NPackInput& input);

    static constexpr quint64 UNIT = 0x200;          // Sizes are counted in these.
    static constexpr qsizetype MAGIC_FIELD = 0x100; // behind the signature
};

}
