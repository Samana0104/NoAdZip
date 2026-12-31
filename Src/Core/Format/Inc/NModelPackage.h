#pragma once

#include "NFileReader.h"
#include "NPackedReader.h"

namespace NoAdZip
{

// Zip archives that hold a 3D model: .3mf and .amf for 3D printers, .usdz, .zae, and .kmz
class NModelPackage final
{
public:
    NModelPackage() = delete;

    // Adds the meshes of the model to the files that are in the archive. Does nothing for other archives.
    static void AddMeshes(NPackedReader& reader, const NFileReaderPtr& file);
};

}
