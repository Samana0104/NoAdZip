#include "NFormatRegistry.h"

#include "N3dStudioFormat.h"
#include "N3dsFormat.h"
#include "N7zFormat.h"
#include "N7zWriter.h"
#include "NAc3dFormat.h"
#include "NAceFormat.h"
#include "NAdditiveFormat.h"
#include "NAlembicFormat.h"
#include "NAlzFormat.h"
#include "NAlzWriter.h"
#include "NAmigaLzxFormat.h"
#include "NAndroidSparseFormat.h"
#include "NApfsFormat.h"
#include "NArFormat.h"
#include "NArcFormat.h"
#include "NArchiveHub.h"
#include "NArjFormat.h"
#include "NAsarFormat.h"
#include "NAseFormat.h"
#include "NBethesdaFormat.h"
#include "NBlendFormat.h"
#include "NBlitzFormat.h"
#include "NCabFormat.h"
#include "NCdFormat.h"
#include "NChdFormat.h"
#include "NChmFormat.h"
#include "NColladaFormat.h"
#include "NCompoundFormat.h"
#include "NCpioFormat.h"
#include "NCramfsFormat.h"
#include "NCsoFormat.h"
#include "NDirectXFormat.h"
#include "NDmgFormat.h"
#include "NDracoFormat.h"
#include "NDxfFormat.h"
#include "NEggFormat.h"
#include "NEggWriter.h"
#include "NElfFormat.h"
#include "NExtFormat.h"
#include "NFatFormat.h"
#include "NFbxFormat.h"
#include "NGameCubeFormat.h"
#include "NGltfFormat.h"
#include "NGodotFormat.h"
#include "NHalfLifeModelFormat.h"
#include "NHfsFormat.h"
#include "NIntelHexFormat.h"
#include "NIqmFormat.h"
#include "NIrrlichtFormat.h"
#include "NIsoFormat.h"
#include "NIsoWriter.h"
#include "NLightwaveFormat.h"
#include "NLzhFormat.h"
#include "NMachFormat.h"
#include "NMd5Format.h"
#include "NMikuFormat.h"
#include "NMilkshapeFormat.h"
#include "NMpqFormat.h"
#include "NNarcFormat.h"
#include "NNintendoDsFormat.h"
#include "NNsisFormat.h"
#include "NNtfsFormat.h"
#include "NOffFormat.h"
#include "NOgreFormat.h"
#include "NOpenGexFormat.h"
#include "NPartitionFormat.h"
#include "NPbpFormat.h"
#include "NPeFormat.h"
#include "NPlyFormat.h"
#include "NQuakeFormat.h"
#include "NQuakeModelFormat.h"
#include "NRarFormat.h"
#include "NRenpyFormat.h"
#include "NRhinoFormat.h"
#include "NRpgMakerFormat.h"
#include "NRpmFormat.h"
#include "NRtfFormat.h"
#include "NSourceFormat.h"
#include "NSqliteFormat.h"
#include "NSquashFormat.h"
#include "NSqueezeFormat.h"
#include "NSqzFormat.h"
#include "NStlFormat.h"
#include "NStreamFormat.h"
#include "NStreamWriter.h"
#include "NTarFormat.h"
#include "NTarWriter.h"
#include "NUnityFormat.h"
#include "NUnrealFormat.h"
#include "NUsdFormat.h"
#include "NUueFormat.h"
#include "NValveTextFormat.h"
#include "NVirtualDiskFormat.h"
#include "NVoxelFormat.h"
#include "NWimFormat.h"
#include "NWimWriter.h"
#include "NX3dFormat.h"
#include "NXarFormat.h"
#include "NXboxDiscFormat.h"
#include "NXp3Format.h"
#include "NZipFormat.h"
#include "NZipWriter.h"
#include "NZooFormat.h"
#include "NZpaqFormat.h"

namespace NoAdZip
{

void NFormatRegistry::Register(NArchiveHub& hub)
{
    // The first match wins. Zip comes after the others, because it also finds archives that start in the middle of a file.
    // Setup programs come first, because they can contain other archives.
    hub.AddFormat(std::make_unique<NNsisFormat>());
    // Packs of games, which programs can contain too
    hub.AddFormat(std::make_unique<NMpqFormat>());
    hub.AddFormat(std::make_unique<NGodotFormat>());
    hub.AddFormat(std::make_unique<NXp3Format>());
    hub.AddFormat(std::make_unique<NQuakeFormat>());
    hub.AddFormat(std::make_unique<NSourceFormat>());
    hub.AddFormat(std::make_unique<NRenpyFormat>());
    hub.AddFormat(std::make_unique<NRpgMakerFormat>());
    hub.AddFormat(std::make_unique<NBethesdaFormat>());
    hub.AddFormat(std::make_unique<NUnrealFormat>());
    hub.AddFormat(std::make_unique<NUnityFormat>());
    hub.AddFormat(std::make_unique<NNintendoDsFormat>());
    hub.AddFormat(std::make_unique<NNarcFormat>());
    hub.AddFormat(std::make_unique<N3dsFormat>());
    hub.AddFormat(std::make_unique<NGameCubeFormat>());
    hub.AddFormat(std::make_unique<NChdFormat>());
    hub.AddFormat(std::make_unique<NCsoFormat>());
    hub.AddFormat(std::make_unique<NPbpFormat>());
    hub.AddFormat(std::make_unique<NXboxDiscFormat>());
    hub.AddFormat(std::make_unique<NCdFormat>());
    hub.AddFormat(std::make_unique<NRtfFormat>());
    // 3D models
    hub.AddFormat(std::make_unique<NGltfFormat>());
    hub.AddFormat(std::make_unique<NFbxFormat>());
    hub.AddFormat(std::make_unique<NBlendFormat>());
    hub.AddFormat(std::make_unique<NStlFormat>());
    hub.AddFormat(std::make_unique<NPlyFormat>());
    hub.AddFormat(std::make_unique<N3dStudioFormat>());
    hub.AddFormat(std::make_unique<NQuakeModelFormat>());
    hub.AddFormat(std::make_unique<NHalfLifeModelFormat>());
    hub.AddFormat(std::make_unique<NMilkshapeFormat>());
    hub.AddFormat(std::make_unique<NMd5Format>());
    hub.AddFormat(std::make_unique<NVoxelFormat>());
    hub.AddFormat(std::make_unique<NMikuFormat>());
    hub.AddFormat(std::make_unique<NLightwaveFormat>());
    hub.AddFormat(std::make_unique<NDirectXFormat>());
    hub.AddFormat(std::make_unique<NColladaFormat>());
    hub.AddFormat(std::make_unique<NUsdFormat>());
    hub.AddFormat(std::make_unique<NRhinoFormat>());
    hub.AddFormat(std::make_unique<NDracoFormat>());
    hub.AddFormat(std::make_unique<NAlembicFormat>());
    hub.AddFormat(std::make_unique<NOffFormat>());
    hub.AddFormat(std::make_unique<NAdditiveFormat>());
    hub.AddFormat(std::make_unique<NX3dFormat>());
    hub.AddFormat(std::make_unique<NAc3dFormat>());
    hub.AddFormat(std::make_unique<NAseFormat>());
    hub.AddFormat(std::make_unique<NBlitzFormat>());
    hub.AddFormat(std::make_unique<NValveTextFormat>());
    hub.AddFormat(std::make_unique<NIqmFormat>());
    hub.AddFormat(std::make_unique<NDxfFormat>());
    hub.AddFormat(std::make_unique<NOgreFormat>());
    hub.AddFormat(std::make_unique<NIrrlichtFormat>());
    hub.AddFormat(std::make_unique<NOpenGexFormat>());
    hub.AddFormat(std::make_unique<N7zFormat>());
    hub.AddFormat(std::make_unique<NCabFormat>());
    hub.AddFormat(std::make_unique<NLzhFormat>());
    hub.AddFormat(std::make_unique<NArjFormat>());
    hub.AddFormat(std::make_unique<NRarFormat>());
    hub.AddFormat(std::make_unique<NWimFormat>());
    hub.AddFormat(std::make_unique<NChmFormat>());
    hub.AddFormat(std::make_unique<NCompoundFormat>());
    hub.AddFormat(std::make_unique<NSquashFormat>());
    hub.AddFormat(std::make_unique<NAceFormat>());
    hub.AddFormat(std::make_unique<NXarFormat>());
    hub.AddFormat(std::make_unique<NVirtualDiskFormat>());
    hub.AddFormat(std::make_unique<NAndroidSparseFormat>());
    hub.AddFormat(std::make_unique<NIsoFormat>());
    hub.AddFormat(std::make_unique<NDmgFormat>());
    hub.AddFormat(std::make_unique<NAsarFormat>());
    hub.AddFormat(std::make_unique<NSqliteFormat>());
    hub.AddFormat(std::make_unique<NAlzFormat>());
    hub.AddFormat(std::make_unique<NEggFormat>());
    hub.AddFormat(std::make_unique<NRpmFormat>());
    hub.AddFormat(std::make_unique<NArFormat>());
    hub.AddFormat(std::make_unique<NStreamFormat>());
    hub.AddFormat(std::make_unique<NCpioFormat>());
    hub.AddFormat(std::make_unique<NTarFormat>());
    hub.AddFormat(std::make_unique<NArcFormat>());
    hub.AddFormat(std::make_unique<NSqueezeFormat>());
    hub.AddFormat(std::make_unique<NZooFormat>());
    hub.AddFormat(std::make_unique<NAmigaLzxFormat>());
    hub.AddFormat(std::make_unique<NSqzFormat>());
    hub.AddFormat(std::make_unique<NZpaqFormat>());
    hub.AddFormat(std::make_unique<NIntelHexFormat>());
    hub.AddFormat(std::make_unique<NUueFormat>());
    hub.AddFormat(std::make_unique<NExtFormat>());
    hub.AddFormat(std::make_unique<NCramfsFormat>());
    hub.AddFormat(std::make_unique<NNtfsFormat>());
    hub.AddFormat(std::make_unique<NHfsFormat>());
    hub.AddFormat(std::make_unique<NApfsFormat>());
    hub.AddFormat(std::make_unique<NPartitionFormat>());
    hub.AddFormat(std::make_unique<NFatFormat>());
    hub.AddFormat(std::make_unique<NZipFormat>());
    // Only for programs without an archive inside
    hub.AddFormat(std::make_unique<NPeFormat>());
    hub.AddFormat(std::make_unique<NElfFormat>());
    hub.AddFormat(std::make_unique<NMachFormat>());

    hub.AddWriter(std::make_unique<NZipWriter>());
    hub.AddWriter(std::make_unique<N7zWriter>());
    hub.AddWriter(std::make_unique<NTarWriter>());
    hub.AddWriter(std::make_unique<NStreamWriter>());
    hub.AddWriter(std::make_unique<NIsoWriter>());
    hub.AddWriter(std::make_unique<NWimWriter>());
    hub.AddWriter(std::make_unique<NAlzWriter>());
    hub.AddWriter(std::make_unique<NEggWriter>());
}

}
