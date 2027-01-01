#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// Packages of Fedora, openSUSE and others. The files are stored under the paths where they get installed.
class NRpmWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] QList<NPackSlot> GetSlots(const QString& suffix) const override;
    [[nodiscard]] bool IsFolderRoot(const QString& suffix) const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;

private:
    // hashes: of the files, in the order of items
    [[nodiscard]] static QByteArray MakeHeader(const NPackJob& job, const QList<NPackItem>& items, const std::vector<QByteArray>& hashes, const QByteArray& payloadHash);
    // Everything in front of the header. isLarge: use the fields for large sizes
    [[nodiscard]] static QByteArray MakeSignature(const NPackJob& job, const QByteArray& header, quint64 payloadSize, quint64 unpackedSize, bool isLarge);
};

}
