#include "NFormatRegistry.h"

#include "N3dStudioFormat.h"
#include "N3dStudioWriter.h"
#include "N3dsFormat.h"
#include "N3dsWriter.h"
#include "N3mfWriter.h"
#include "N7zFormat.h"
#include "N7zWriter.h"
#include "NAacFormat.h"
#include "NAacWriter.h"
#include "NAc3dFormat.h"
#include "NAc3dWriter.h"
#include "NAceFormat.h"
#include "NAceWriter.h"
#include "NAdditiveFormat.h"
#include "NAdxFormat.h"
#include "NAdxWriter.h"
#include "NAesCryptFormat.h"
#include "NAesCryptWriter.h"
#include "NAlembicFormat.h"
#include "NAlembicWriter.h"
#include "NAlzFormat.h"
#include "NAlzWriter.h"
#include "NAmfWriter.h"
#include "NAmigaLzxFormat.h"
#include "NAmigaLzxWriter.h"
#include "NAndroidSparseFormat.h"
#include "NAndroidSparseWriter.h"
#include "NApfsFormat.h"
#include "NApfsWriter.h"
#include "NAppleArchiveFormat.h"
#include "NAppleArchiveWriter.h"
#include "NArFormat.h"
#include "NArWriter.h"
#include "NArcFormat.h"
#include "NArcWriter.h"
#include "NArchiveHub.h"
#include "NArjFormat.h"
#include "NArjWriter.h"
#include "NAsarFormat.h"
#include "NAsarWriter.h"
#include "NAseFormat.h"
#include "NAseWriter.h"
#include "NAviFormat.h"
#include "NAviWriter.h"
#include "NBethesdaFormat.h"
#include "NBethesdaWriter.h"
#include "NBlendFormat.h"
#include "NBlendWriter.h"
#include "NBlitzFormat.h"
#include "NBlitzWriter.h"
#include "NBootFormat.h"
#include "NBootWriter.h"
#include "NBurnFormat.h"
#include "NCabFormat.h"
#include "NCabWriter.h"
#include "NCafFormat.h"
#include "NCdFormat.h"
#include "NCdWriter.h"
#include "NCdrdaoFormat.h"
#include "NChdFormat.h"
#include "NChdWriter.h"
#include "NChmFormat.h"
#include "NChmWriter.h"
#include "NChromiumFormat.h"
#include "NCloneCdFormat.h"
#include "NCloneCdWriter.h"
#include "NColladaFormat.h"
#include "NColladaWriter.h"
#include "NCompactProFormat.h"
#include "NCompactProWriter.h"
#include "NCompoundFormat.h"
#include "NCompoundWriter.h"
#include "NCpioFormat.h"
#include "NCpioWriter.h"
#include "NCramfsFormat.h"
#include "NCramfsWriter.h"
#include "NCriFormat.h"
#include "NCriWriter.h"
#include "NCrxWriter.h"
#include "NCsoFormat.h"
#include "NCsoWriter.h"
#include "NDebWriter.h"
#include "NDirectXFormat.h"
#include "NDirectXWriter.h"
#include "NDiscJugglerFormat.h"
#include "NDiscJugglerWriter.h"
#include "NDmgFormat.h"
#include "NDmgWriter.h"
#include "NDotnetFormat.h"
#include "NDracoFormat.h"
#include "NDracoWriter.h"
#include "NDsdFormat.h"
#include "NDsdWriter.h"
#include "NDxfFormat.h"
#include "NDxfWriter.h"
#include "NEaPackFormat.h"
#include "NEaPackWriter.h"
#include "NEggFormat.h"
#include "NEggWriter.h"
#include "NElfFormat.h"
#include "NExtFormat.h"
#include "NExtWriter.h"
#include "NFatFormat.h"
#include "NFatWriter.h"
#include "NFbxFormat.h"
#include "NFbxWriter.h"
#include "NFirmwareFormat.h"
#include "NFirmwareWriter.h"
#include "NFlacFormat.h"
#include "NFlacWriter.h"
#include "NFlashFormat.h"
#include "NFloppyFormat.h"
#include "NFloppyWriter.h"
#include "NFmodFormat.h"
#include "NFmodWriter.h"
#include "NGameCubeFormat.h"
#include "NGameCubeWriter.h"
#include "NGameDiscWriter.h"
#include "NGameMakerFormat.h"
#include "NGameMakerWriter.h"
#include "NGltfFormat.h"
#include "NGltfWriter.h"
#include "NGodotFormat.h"
#include "NGodotWriter.h"
#include "NGravityFormat.h"
#include "NGravityWriter.h"
#include "NHalfLifeModelFormat.h"
#include "NHcaFormat.h"
#include "NHfsFormat.h"
#include "NHfsWriter.h"
#include "NIcuFormat.h"
#include "NIdTechFormat.h"
#include "NInnoFormat.h"
#include "NIntelHexFormat.h"
#include "NIntelHexWriter.h"
#include "NIqmFormat.h"
#include "NIqmWriter.h"
#include "NIrrlichtFormat.h"
#include "NIrrlichtWriter.h"
#include "NIsoFormat.h"
#include "NIsoWriter.h"
#include "NIszFormat.h"
#include "NJaiFormat.h"
#include "NLightwaveFormat.h"
#include "NLightwaveWriter.h"
#include "NLockedDiskWriter.h"
#include "NLossyFormat.h"
#include "NLzhFormat.h"
#include "NLzhWriter.h"
#include "NMacWrapFormat.h"
#include "NMacWrapWriter.h"
#include "NMachFormat.h"
#include "NMailFormat.h"
#include "NMailWriter.h"
#include "NMaxisFormat.h"
#include "NMaxisWriter.h"
#include "NMd5Format.h"
#include "NMd5Writer.h"
#include "NMediaDescriptorFormat.h"
#include "NMediaDescriptorWriter.h"
#include "NMfsWriter.h"
#include "NMikuFormat.h"
#include "NMikuWriter.h"
#include "NMilkshapeFormat.h"
#include "NMilkshapeWriter.h"
#include "NMobiFormat.h"
#include "NMobiWriter.h"
#include "NMonkeyFormat.h"
#include "NMonkeyWriter.h"
#include "NMp4Format.h"
#include "NMp4Writer.h"
#include "NMpegFormat.h"
#include "NMpegWriter.h"
#include "NMpqFormat.h"
#include "NMpqWriter.h"
#include "NMsiWriter.h"
#include "NNarcFormat.h"
#include "NNarcWriter.h"
#include "NNeroFormat.h"
#include "NNeroWriter.h"
#include "NNintendoDsFormat.h"
#include "NNintendoDsWriter.h"
#include "NNsisFormat.h"
#include "NNtfsFormat.h"
#include "NNtfsWriter.h"
#include "NOffFormat.h"
#include "NOffWriter.h"
#include "NOggFormat.h"
#include "NOggWriter.h"
#include "NOgreFormat.h"
#include "NOgreWriter.h"
#include "NOpenGexFormat.h"
#include "NOpenGexWriter.h"
#include "NPackageWriter.h"
#include "NParamFormat.h"
#include "NParamWriter.h"
#include "NPartitionFormat.h"
#include "NPbpFormat.h"
#include "NPbpWriter.h"
#include "NPdfFormat.h"
#include "NPdfWriter.h"
#include "NPeFormat.h"
#include "NPgpFormat.h"
#include "NPgpWriter.h"
#include "NPlyFormat.h"
#include "NPlyWriter.h"
#include "NPsarcFormat.h"
#include "NPsarcWriter.h"
#include "NPstFormat.h"
#include "NPythonFormat.h"
#include "NQuakeFormat.h"
#include "NQuakeModelFormat.h"
#include "NQuakeModelWriter.h"
#include "NQuakeWriter.h"
#include "NRarFormat.h"
#include "NRenpyFormat.h"
#include "NRenpyWriter.h"
#include "NRhinoFormat.h"
#include "NRhinoWriter.h"
#include "NRpgMakerFormat.h"
#include "NRpgMakerWriter.h"
#include "NRpmFormat.h"
#include "NRpmWriter.h"
#include "NRtfFormat.h"
#include "NRtfWriter.h"
#include "NSacdFormat.h"
#include "NShieldFormat.h"
#include "NShortenFormat.h"
#include "NShortenWriter.h"
#include "NSourceFormat.h"
#include "NSourceWriter.h"
#include "NSpikeFormat.h"
#include "NSpikeWriter.h"
#include "NSqliteFormat.h"
#include "NSqliteWriter.h"
#include "NSquashFormat.h"
#include "NSquashWriter.h"
#include "NSqueezeFormat.h"
#include "NSqueezeWriter.h"
#include "NSqzFormat.h"
#include "NSqzWriter.h"
#include "NStlFormat.h"
#include "NStlWriter.h"
#include "NStreamFormat.h"
#include "NStreamWriter.h"
#include "NStuffItFormat.h"
#include "NStuffItWriter.h"
#include "NSuperFormat.h"
#include "NSuperWriter.h"
#include "NSwitchFormat.h"
#include "NSwitchWriter.h"
#include "NTarFormat.h"
#include "NTarWriter.h"
#include "NTnefFormat.h"
#include "NTtaFormat.h"
#include "NTtaWriter.h"
#include "NUbiFormat.h"
#include "NUbiWriter.h"
#include "NUdfWriter.h"
#include "NUnityAssetsWriter.h"
#include "NUnityFormat.h"
#include "NUnityWriter.h"
#include "NUnrealFormat.h"
#include "NUnrealStoreFormat.h"
#include "NUnrealWriter.h"
#include "NUpdateFormat.h"
#include "NUsdFormat.h"
#include "NUsdWriter.h"
#include "NUueFormat.h"
#include "NUueWriter.h"
#include "NValveTextFormat.h"
#include "NValveTextWriter.h"
#include "NVeraFormat.h"
#include "NVideoFormat.h"
#include "NVideoWriter.h"
#include "NVirtualDiskFormat.h"
#include "NVirtualDiskWriter.h"
#include "NVolumeFormat.h"
#include "NVolumeWriter.h"
#include "NVoxelFormat.h"
#include "NVoxelWriter.h"
#include "NVrmWriter.h"
#include "NWaveFormat.h"
#include "NWaveWriter.h"
#include "NWavpackFormat.h"
#include "NWavpackWriter.h"
#include "NWebFontFormat.h"
#include "NWebFontWriter.h"
#include "NWimFormat.h"
#include "NWimWriter.h"
#include "NWrappedFormat.h"
#include "NWwiseBankFormat.h"
#include "NWwiseFormat.h"
#include "NWwiseWriter.h"
#include "NX3dFormat.h"
#include "NX3dWriter.h"
#include "NXarFormat.h"
#include "NXarWriter.h"
#include "NXboxDiscFormat.h"
#include "NXboxDiscWriter.h"
#include "NXp3Format.h"
#include "NXp3Writer.h"
#include "NZipFormat.h"
#include "NZipWriter.h"
#include "NZooFormat.h"
#include "NZooWriter.h"
#include "NZpaqFormat.h"
#include "NZpaqWriter.h"

namespace NoAdZip
{

void NFormatRegistry::Register(NArchiveHub& hub)
{
    // The first match wins. Zip comes after the others, because it also finds archives that start in the middle of a file.
    // Setup programs come first, because they can contain other archives.
    hub.AddFormat(std::make_unique<NNsisFormat>());
    hub.AddFormat(std::make_unique<NInnoFormat>());
    hub.AddFormat(std::make_unique<NBurnFormat>());
    hub.AddFormat(std::make_unique<NShieldFormat>());
    hub.AddFormat(std::make_unique<NDotnetFormat>());
    hub.AddFormat(std::make_unique<NPythonFormat>());
    // Packs of games, which programs can contain too
    hub.AddFormat(std::make_unique<NMpqFormat>());
    hub.AddFormat(std::make_unique<NGodotFormat>());
    hub.AddFormat(std::make_unique<NGravityFormat>());
    hub.AddFormat(std::make_unique<NXp3Format>());
    hub.AddFormat(std::make_unique<NQuakeFormat>());
    hub.AddFormat(std::make_unique<NSourceFormat>());
    hub.AddFormat(std::make_unique<NRenpyFormat>());
    hub.AddFormat(std::make_unique<NRpgMakerFormat>());
    hub.AddFormat(std::make_unique<NBethesdaFormat>());
    hub.AddFormat(std::make_unique<NUnrealFormat>());
    hub.AddFormat(std::make_unique<NUnrealStoreFormat>());
    hub.AddFormat(std::make_unique<NGameMakerFormat>());
    hub.AddFormat(std::make_unique<NIdTechFormat>());
    hub.AddFormat(std::make_unique<NChromiumFormat>());
    hub.AddFormat(std::make_unique<NUnityFormat>());
    hub.AddFormat(std::make_unique<NNintendoDsFormat>());
    hub.AddFormat(std::make_unique<NNarcFormat>());
    hub.AddFormat(std::make_unique<N3dsFormat>());
    hub.AddFormat(std::make_unique<NSwitchFormat>());
    hub.AddFormat(std::make_unique<NGameCubeFormat>());
    hub.AddFormat(std::make_unique<NChdFormat>());
    hub.AddFormat(std::make_unique<NDiscJugglerFormat>());
    hub.AddFormat(std::make_unique<NNeroFormat>());
    hub.AddFormat(std::make_unique<NCloneCdFormat>());
    hub.AddFormat(std::make_unique<NMediaDescriptorFormat>());
    hub.AddFormat(std::make_unique<NCsoFormat>());
    hub.AddFormat(std::make_unique<NPbpFormat>());
    hub.AddFormat(std::make_unique<NPsarcFormat>());
    hub.AddFormat(std::make_unique<NWwiseBankFormat>());
    hub.AddFormat(std::make_unique<NFmodFormat>());
    hub.AddFormat(std::make_unique<NCriFormat>());
    hub.AddFormat(std::make_unique<NSpikeFormat>());
    hub.AddFormat(std::make_unique<NJaiFormat>());
    hub.AddFormat(std::make_unique<NMaxisFormat>());
    hub.AddFormat(std::make_unique<NEaPackFormat>());
    hub.AddFormat(std::make_unique<NParamFormat>());
    hub.AddFormat(std::make_unique<NXboxDiscFormat>());
    hub.AddFormat(std::make_unique<NCdFormat>());
    hub.AddFormat(std::make_unique<NCdrdaoFormat>());
    hub.AddFormat(std::make_unique<NRtfFormat>());
    hub.AddFormat(std::make_unique<NMobiFormat>());
    hub.AddFormat(std::make_unique<NWebFontFormat>());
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
    // Video
    hub.AddFormat(std::make_unique<NAviFormat>());
    hub.AddFormat(std::make_unique<NFlashFormat>());
    // Sound
    hub.AddFormat(std::make_unique<NFlacFormat>());
    hub.AddFormat(std::make_unique<NMp4Format>());
    hub.AddFormat(std::make_unique<NTtaFormat>());
    hub.AddFormat(std::make_unique<NSacdFormat>());
    hub.AddFormat(std::make_unique<NDsdFormat>());
    hub.AddFormat(std::make_unique<NShortenFormat>());
    hub.AddFormat(std::make_unique<NCafFormat>());
    hub.AddFormat(std::make_unique<NMonkeyFormat>());
    hub.AddFormat(std::make_unique<NWavpackFormat>());
    hub.AddFormat(std::make_unique<NAdxFormat>());
    hub.AddFormat(std::make_unique<NHcaFormat>());
    hub.AddFormat(std::make_unique<NWwiseFormat>());
    hub.AddFormat(std::make_unique<NWaveFormat>());
    hub.AddFormat(std::make_unique<NMpegFormat>());
    hub.AddFormat(std::make_unique<NAacFormat>());
    hub.AddFormat(std::make_unique<NLossyFormat>());
    hub.AddFormat(std::make_unique<NVideoFormat>());
    hub.AddFormat(std::make_unique<NOggFormat>());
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
    hub.AddFormat(std::make_unique<NSuperFormat>());
    hub.AddFormat(std::make_unique<NUpdateFormat>());
    hub.AddFormat(std::make_unique<NBootFormat>());
    hub.AddFormat(std::make_unique<NIsoFormat>());
    hub.AddFormat(std::make_unique<NIszFormat>());
    hub.AddFormat(std::make_unique<NFloppyFormat>());
    hub.AddFormat(std::make_unique<NDmgFormat>());
    hub.AddFormat(std::make_unique<NAsarFormat>());
    hub.AddFormat(std::make_unique<NIcuFormat>());
    hub.AddFormat(std::make_unique<NSqliteFormat>());
    hub.AddFormat(std::make_unique<NAlzFormat>());
    hub.AddFormat(std::make_unique<NEggFormat>());
    hub.AddFormat(std::make_unique<NRpmFormat>());
    hub.AddFormat(std::make_unique<NArFormat>());
    hub.AddFormat(std::make_unique<NStreamFormat>());
    hub.AddFormat(std::make_unique<NAesCryptFormat>());
    hub.AddFormat(std::make_unique<NPgpFormat>());
    hub.AddFormat(std::make_unique<NCpioFormat>());
    hub.AddFormat(std::make_unique<NAppleArchiveFormat>());
    hub.AddFormat(std::make_unique<NTarFormat>());
    hub.AddFormat(std::make_unique<NArcFormat>());
    hub.AddFormat(std::make_unique<NStuffItFormat>());
    hub.AddFormat(std::make_unique<NCompactProFormat>());
    hub.AddFormat(std::make_unique<NMacWrapFormat>());
    hub.AddFormat(std::make_unique<NSqueezeFormat>());
    hub.AddFormat(std::make_unique<NZooFormat>());
    hub.AddFormat(std::make_unique<NAmigaLzxFormat>());
    hub.AddFormat(std::make_unique<NSqzFormat>());
    hub.AddFormat(std::make_unique<NZpaqFormat>());
    hub.AddFormat(std::make_unique<NIntelHexFormat>());
    hub.AddFormat(std::make_unique<NUueFormat>());
    hub.AddFormat(std::make_unique<NMailFormat>());
    hub.AddFormat(std::make_unique<NTnefFormat>());
    hub.AddFormat(std::make_unique<NPstFormat>());
    hub.AddFormat(std::make_unique<NPdfFormat>());
    hub.AddFormat(std::make_unique<NExtFormat>());
    hub.AddFormat(std::make_unique<NCramfsFormat>());
    hub.AddFormat(std::make_unique<NUbiFormat>());
    hub.AddFormat(std::make_unique<NWrappedFormat>());
    hub.AddFormat(std::make_unique<NVeraFormat>());
    for(const NVolumeKind kind : NVolumeFormat::GetKinds())
    {
        hub.AddFormat(std::make_unique<NVolumeFormat>(kind));
    }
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
    hub.AddFormat(std::make_unique<NFirmwareFormat>()); // looks for its volumes in the whole file

    hub.AddWriter(std::make_unique<NZipWriter>());
    hub.AddWriter(std::make_unique<N7zWriter>());
    hub.AddWriter(std::make_unique<NTarWriter>());
    hub.AddWriter(std::make_unique<NStreamWriter>());
    hub.AddWriter(std::make_unique<NAesCryptWriter>());
    hub.AddWriter(std::make_unique<NPgpWriter>());
    hub.AddWriter(std::make_unique<NIsoWriter>());
    hub.AddWriter(std::make_unique<NWimWriter>());
    hub.AddWriter(std::make_unique<NAlzWriter>());
    hub.AddWriter(std::make_unique<NEggWriter>());
    hub.AddWriter(std::make_unique<NArWriter>());
    hub.AddWriter(std::make_unique<NDebWriter>());
    hub.AddWriter(std::make_unique<NCpioWriter>());
    hub.AddWriter(std::make_unique<NAppleArchiveWriter>());
    hub.AddWriter(std::make_unique<NRpmWriter>());
    hub.AddWriter(std::make_unique<NXarWriter>());
    hub.AddWriter(std::make_unique<NSquashWriter>());
    hub.AddWriter(std::make_unique<NCramfsWriter>());
    hub.AddWriter(std::make_unique<NCabWriter>());
    hub.AddWriter(std::make_unique<NAsarWriter>());
    hub.AddWriter(std::make_unique<NUueWriter>());
    hub.AddWriter(std::make_unique<NStuffItWriter>());
    hub.AddWriter(std::make_unique<NCompactProWriter>());
    hub.AddWriter(std::make_unique<NMacWrapWriter>());
    hub.AddWriter(std::make_unique<NIntelHexWriter>());
    hub.AddWriter(std::make_unique<NFirmwareWriter>());
    hub.AddWriter(std::make_unique<NPackageWriter>());
    hub.AddWriter(std::make_unique<NCrxWriter>());
    hub.AddWriter(std::make_unique<NCompoundWriter>());
    hub.AddWriter(std::make_unique<NFatWriter>());
    hub.AddWriter(std::make_unique<NFloppyWriter>());
    hub.AddWriter(std::make_unique<NVirtualDiskWriter>());
    hub.AddWriter(std::make_unique<NLockedDiskWriter>());
    hub.AddWriter(std::make_unique<NAndroidSparseWriter>());
    hub.AddWriter(std::make_unique<NSuperWriter>());
    hub.AddWriter(std::make_unique<NBootWriter>());
    hub.AddWriter(std::make_unique<NDmgWriter>());
    hub.AddWriter(std::make_unique<NCsoWriter>());
    hub.AddWriter(std::make_unique<NGameDiscWriter>());
    hub.AddWriter(std::make_unique<NQuakeWriter>());
    hub.AddWriter(std::make_unique<NUnrealWriter>());
    hub.AddWriter(std::make_unique<NGameMakerWriter>());
    hub.AddWriter(std::make_unique<NSourceWriter>());
    hub.AddWriter(std::make_unique<NBethesdaWriter>());
    hub.AddWriter(std::make_unique<NGodotWriter>());
    hub.AddWriter(std::make_unique<NGravityWriter>());
    hub.AddWriter(std::make_unique<NRenpyWriter>());
    hub.AddWriter(std::make_unique<NRpgMakerWriter>());
    hub.AddWriter(std::make_unique<NXp3Writer>());
    hub.AddWriter(std::make_unique<NMpqWriter>());
    hub.AddWriter(std::make_unique<NNarcWriter>());
    hub.AddWriter(std::make_unique<NPbpWriter>());
    hub.AddWriter(std::make_unique<NPsarcWriter>());
    hub.AddWriter(std::make_unique<NWwiseWriter>());
    hub.AddWriter(std::make_unique<NFmodWriter>());
    hub.AddWriter(std::make_unique<NCriWriter>());
    hub.AddWriter(std::make_unique<NSpikeWriter>());
    hub.AddWriter(std::make_unique<NMaxisWriter>());
    hub.AddWriter(std::make_unique<NEaPackWriter>());
    hub.AddWriter(std::make_unique<NParamWriter>());
    hub.AddWriter(std::make_unique<NXboxDiscWriter>());
    hub.AddWriter(std::make_unique<NGameCubeWriter>());
    hub.AddWriter(std::make_unique<NNintendoDsWriter>());
    hub.AddWriter(std::make_unique<NAviWriter>());
    hub.AddWriter(std::make_unique<NVideoWriter>());
    hub.AddWriter(std::make_unique<NWaveWriter>());
    hub.AddWriter(std::make_unique<NAdxWriter>());
    hub.AddWriter(std::make_unique<NFlacWriter>());
    hub.AddWriter(std::make_unique<NMp4Writer>());
    hub.AddWriter(std::make_unique<NTtaWriter>());
    hub.AddWriter(std::make_unique<NWavpackWriter>());
    hub.AddWriter(std::make_unique<NShortenWriter>());
    hub.AddWriter(std::make_unique<NMonkeyWriter>());
    hub.AddWriter(std::make_unique<NMpegWriter>());
    hub.AddWriter(std::make_unique<NAacWriter>());
    hub.AddWriter(std::make_unique<NOggWriter>());
    hub.AddWriter(std::make_unique<NDsdWriter>());
    hub.AddWriter(std::make_unique<NCdWriter>());
    hub.AddWriter(std::make_unique<NNeroWriter>());
    hub.AddWriter(std::make_unique<NCloneCdWriter>());
    hub.AddWriter(std::make_unique<NMediaDescriptorWriter>());
    hub.AddWriter(std::make_unique<NDiscJugglerWriter>());
    hub.AddWriter(std::make_unique<NChdWriter>());
    hub.AddWriter(std::make_unique<NGltfWriter>());
    hub.AddWriter(std::make_unique<NVrmWriter>());
    hub.AddWriter(std::make_unique<NStlWriter>());
    hub.AddWriter(std::make_unique<NPlyWriter>());
    hub.AddWriter(std::make_unique<NOffWriter>());
    hub.AddWriter(std::make_unique<N3mfWriter>());
    hub.AddWriter(std::make_unique<NAmfWriter>());
    hub.AddWriter(std::make_unique<NColladaWriter>());
    hub.AddWriter(std::make_unique<NX3dWriter>());
    hub.AddWriter(std::make_unique<NUsdWriter>());
    hub.AddWriter(std::make_unique<NAc3dWriter>());
    hub.AddWriter(std::make_unique<NDxfWriter>());
    hub.AddWriter(std::make_unique<NAseWriter>());
    hub.AddWriter(std::make_unique<NValveTextWriter>());
    hub.AddWriter(std::make_unique<NDirectXWriter>());
    hub.AddWriter(std::make_unique<NOpenGexWriter>());
    hub.AddWriter(std::make_unique<NIrrlichtWriter>());
    hub.AddWriter(std::make_unique<NMd5Writer>());
    hub.AddWriter(std::make_unique<N3dStudioWriter>());
    hub.AddWriter(std::make_unique<NLightwaveWriter>());
    hub.AddWriter(std::make_unique<NMilkshapeWriter>());
    hub.AddWriter(std::make_unique<NBlitzWriter>());
    hub.AddWriter(std::make_unique<NMikuWriter>());
    hub.AddWriter(std::make_unique<NIqmWriter>());
    hub.AddWriter(std::make_unique<NOgreWriter>());
    hub.AddWriter(std::make_unique<NFbxWriter>());
    hub.AddWriter(std::make_unique<NDracoWriter>());
    hub.AddWriter(std::make_unique<NQuakeModelWriter>());
    hub.AddWriter(std::make_unique<NVoxelWriter>());
    hub.AddWriter(std::make_unique<NLzhWriter>());
    hub.AddWriter(std::make_unique<NArjWriter>());
    hub.AddWriter(std::make_unique<NZooWriter>());
    hub.AddWriter(std::make_unique<NArcWriter>());
    hub.AddWriter(std::make_unique<NAceWriter>());
    hub.AddWriter(std::make_unique<NSqzWriter>());
    hub.AddWriter(std::make_unique<NAmigaLzxWriter>());
    hub.AddWriter(std::make_unique<NSqueezeWriter>());
    hub.AddWriter(std::make_unique<NRtfWriter>());
    hub.AddWriter(std::make_unique<NMobiWriter>());
    hub.AddWriter(std::make_unique<NWebFontWriter>());
    hub.AddWriter(std::make_unique<NSqliteWriter>());
    hub.AddWriter(std::make_unique<NUnityWriter>());
    hub.AddWriter(std::make_unique<NUnityAssetsWriter>());
    hub.AddWriter(std::make_unique<NExtWriter>());
    hub.AddWriter(std::make_unique<NUbiWriter>());
    for(const NVolumeKind kind : NVolumeWriter::GetKinds())
    {
        hub.AddWriter(std::make_unique<NVolumeWriter>(kind));
    }
    hub.AddWriter(std::make_unique<NHfsWriter>());
    hub.AddWriter(std::make_unique<NMfsWriter>());
    hub.AddWriter(std::make_unique<NAlembicWriter>());
    hub.AddWriter(std::make_unique<NRhinoWriter>());
    hub.AddWriter(std::make_unique<NBlendWriter>());
    hub.AddWriter(std::make_unique<NChmWriter>());
    hub.AddWriter(std::make_unique<N3dsWriter>());
    hub.AddWriter(std::make_unique<NSwitchWriter>());
    hub.AddWriter(std::make_unique<NMsiWriter>());
    hub.AddWriter(std::make_unique<NUdfWriter>());
    hub.AddWriter(std::make_unique<NNtfsWriter>());
    hub.AddWriter(std::make_unique<NApfsWriter>());
    hub.AddWriter(std::make_unique<NZpaqWriter>());
    hub.AddWriter(std::make_unique<NMailWriter>());
    hub.AddWriter(std::make_unique<NPdfWriter>());
}

}
