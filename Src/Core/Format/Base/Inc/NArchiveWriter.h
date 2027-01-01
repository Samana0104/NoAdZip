#pragma once

#include <QHash>
#include <QStringList>

#include "NFileWriter.h"
#include "NPackInput.h"
#include "NPackItem.h"
#include "NPackLevel.h"
#include "NPackSlot.h"

namespace NoAdZip
{

// What goes into a new archive
struct NPackJob
{
    QList<NPackItem> items; // folders come before what is in them
    QString suffix;         // one of the extensions of the writer
    NPackLevel level = NPackLevel::NORMAL;
    QString password;               // empty for no encryption
    QHash<QString, QString> values; // of the slots for texts and choices, by their keys

    // The files in a slot, without folders. Throws UNSUPPORTED if there is a link, which most formats cannot store.
    [[nodiscard]] QList<NPackItem> GetFiles(const QString& slot = NPackSlot::MAIN) const;
    // The only file in a slot, or nullptr
    [[nodiscard]] const NPackItem* FindFile(const QString& slot) const;
    // The same for a slot that is required
    [[nodiscard]] const NPackItem& GetFile(const QString& slot) const;
};

// Writes new archives in one format. To add one, implement this and register it in NFormatRegistry::Register.
class NArchiveWriter
{
public:
    NArchiveWriter() = default;
    virtual ~NArchiveWriter() = default;
    NArchiveWriter(const NArchiveWriter&) = delete;
    NArchiveWriter& operator=(const NArchiveWriter&) = delete;

    // Lowercase extensions without the dot
    [[nodiscard]] virtual QStringList GetSuffixes() const = 0;
    // False if the format can only pack a single file
    [[nodiscard]] virtual bool CanPackMany() const;
    [[nodiscard]] virtual bool CanEncrypt() const;
    // The places that the user can fill. suffix: one of the extensions
    [[nodiscard]] virtual QList<NPackSlot> GetSlots(const QString& suffix) const;
    // True if a single folder stands for what is in it. Games look for their files at the top of a pack.
    [[nodiscard]] virtual bool IsFolderRoot(const QString& suffix) const;
    // Runs on a worker thread. May throw NArchiveError.
    virtual void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const = 0;
};

}
