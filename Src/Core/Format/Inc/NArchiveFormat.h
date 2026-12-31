#pragma once

#include <QByteArray>
#include <QStringList>

#include "NArchiveReader.h"
#include "NFileReader.h"

namespace NoAdZip
{

// An archive format. To add one, implement this and register it in NFormatRegistry::Register.
// Both functions run on a worker thread and may throw NArchiveError.
class NArchiveFormat
{
public:
    NArchiveFormat() = default;
    virtual ~NArchiveFormat() = default;
    NArchiveFormat(const NArchiveFormat&) = delete;
    NArchiveFormat& operator=(const NArchiveFormat&) = delete;

    // Lowercase extensions without the dot: "zip", "7z", "tar.gz"
    [[nodiscard]] virtual QStringList GetSuffixes() const = 0;
    // Recognizes the file by its content. The file name can be wrong or have no extension.
    [[nodiscard]] virtual bool IsMatch(const NFileReader& file) const = 0;
    // Reads the list of entries.
    [[nodiscard]] virtual NArchiveReaderPtr Open(const NFileReaderPtr& file) const = 0;
};

}
