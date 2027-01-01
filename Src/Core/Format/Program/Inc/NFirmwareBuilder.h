#pragma once

#include "NFirmwareParts.h"
#include "NPackInput.h"
#include "NPackLevel.h"
#include "NPackTree.h"

namespace NoAdZip
{

// Puts UEFI firmware together from the folders that NFirmwareParser makes, or from any programs and files.
// Programs that run in place are bound to their address. They only start if everything before them keeps its size.
class NFirmwareBuilder final
{
public:
    NFirmwareBuilder(const NPackInput& input, NPackLevel level);

    // A whole chip if there are areas, or volumes with their places in the names. Otherwise one volume with everything.
    [[nodiscard]] QByteArray MakeImage(const NPackNode& folder) const;
    // Packs the image and puts it into a new volume.
    [[nodiscard]] QByteArray WrapImage(const QByteArray& image, const NFirmwareParts::NPacking& packing) const;

private:
    using NRow = NFirmwareParts::NRow;
    using NRows = QHash<QString, NRow>;

    struct NFile
    {
        QByteArray guid;
        quint8 type = 0;
        quint8 attributes = 0;
        QByteArray body;
    };

    [[nodiscard]] QByteArray MakeAreas(const NPackNode& folder, const NPackNode& descriptor) const;
    [[nodiscard]] QByteArray MakePlaced(const NPackNode& folder) const;
    [[nodiscard]] QByteArray MakeVolume(const NPackNode& folder) const;
    [[nodiscard]] static QByteArray MakeVolume(const NRow& volume, const std::vector<NFile>& files);
    [[nodiscard]] NFile MakeFile(const NPackNode& node, const NRows& rows) const;
    // path: of the folder inside of the volume. name: of the file that the sections belong to
    [[nodiscard]] QByteArray MakeSections(const NPackNode& folder, const QString& path, const QString& name, const NRows& rows) const;
    [[nodiscard]] QByteArray MakeSection(const NPackNode& node, const QString& path, const QString& name, const NRows& rows) const;
    [[nodiscard]] QByteArray Pack(const NFirmwareParts::NPacking& packing, const QByteArray& sections) const;

    const NPackInput& input;
    NPackLevel level;
};

}
