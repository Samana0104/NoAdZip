#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// Packages of Debian and Ubuntu. The folder DEBIAN holds the description and the scripts, as for dpkg-deb.
// Without it, the description is made from the texts. The files of an unpacked package are only put together again.
class NDebWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] QList<NPackSlot> GetSlots(const QString& suffix) const override;
    [[nodiscard]] bool IsFolderRoot(const QString& suffix) const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;

private:
    [[nodiscard]] static QByteArray MakeControl(const NPackJob& job, quint64 totalSize);
};

}
