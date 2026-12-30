#pragma once

#include <QStringList>

#include "NFileWriter.h"
#include "NPackInput.h"
#include "NPackItem.h"
#include "NPackLevel.h"

namespace NoAdZip
{

// What goes into a new archive
struct NPackJob
{
    QList<NPackItem> items; // folders come before what is in them
    QString suffix;         // one of the extensions of the writer
    NPackLevel level = NPackLevel::NORMAL;
    QString password; // empty for no encryption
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
    [[nodiscard]] virtual bool CanPackMany() const = 0;
    [[nodiscard]] virtual bool CanEncrypt() const = 0;
    // Runs on a worker thread. May throw NArchiveError.
    virtual void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const = 0;
};

}
