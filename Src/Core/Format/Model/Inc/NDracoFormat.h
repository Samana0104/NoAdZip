#pragma once

#include "NArchiveFormat.h"
#include "NDracoBlock.h"
#include "NModelMesh.h"

namespace NoAdZip
{

// A single mesh that is packed with Draco (.drc). glTF files contain them too.
class NDracoFormat final : public NArchiveFormat
{
public:
    // Which attributes make up the mesh. nullptr if there is none
    struct NParts
    {
        const NDracoAttribute* points = nullptr;
        const NDracoAttribute* normals = nullptr;
        const NDracoAttribute* coords = nullptr;
        const NDracoAttribute* colors = nullptr;
    };

    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;

    // Adds the triangles to a mesh. Throws DAMAGED if there are no points.
    static void Append(NModelMesh& mesh, const NParts& parts, int material);
};

}
