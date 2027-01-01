#pragma once

#include "NArchiveWriter.h"
#include "NPackLayout.h"

namespace NoAdZip
{

// ISO 9660 disc images with the long names of Rock Ridge and Joliet
class NIsoWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool CanPackMany() const override;
    [[nodiscard]] bool CanEncrypt() const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;

    static constexpr quint64 SYSTEM_SIZE = 32 * 1024;
    // The image as it would be written, for formats that pack one. firstSector: where it starts on the disc
    // system: what consoles start from, in front of the file system. Not larger than SYSTEM_SIZE.
    [[nodiscard]] static NPackLayout MakeLayout(const QList<NPackItem>& items, quint32 firstSector = 0, const QByteArray& system = {});
};

}
