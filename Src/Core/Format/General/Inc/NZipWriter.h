#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// What some formats that are zip files inside ask for
struct NZipOptions
{
    QStringList storedPaths; // files that must not be packed
    bool isStored = false;   // for all files
    size_t alignment = 1;    // where the data of stored files starts
    quint16 paddingId = 0;   // marks the space that is left for this
    bool hasTimes = true;    // exact times, in a field that some programs do not expect
    bool isInOrder = false;  // nothing is replaced after it was written. Each file has to fit into memory for this.
};

// Zip with Deflate (or XZ for zipx), UTF-8 names, and Zip64 where it is needed. Encrypts with AES-256 in the way of WinZip.
class NZipWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool CanPackMany() const override;
    [[nodiscard]] bool CanEncrypt() const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;

    static void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out, const NZipOptions& options);
};

}
