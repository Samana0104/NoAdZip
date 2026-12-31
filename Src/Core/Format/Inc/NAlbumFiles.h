#pragma once

#include "NArchiveReader.h"
#include "NAudioFormat.h"
#include "NCueSheet.h"
#include "NTrackFiles.h"

namespace NoAdZip
{

// Splits sound into the tracks of a list (.cue).
class NAlbumFiles final
{
public:
    NAlbumFiles() = delete;

    // The tracks that lie in one file. path: of the file, which can have another suffix in the list because it was packed later
    [[nodiscard]] static std::vector<NSoundTrack> FindTracks(const NCueSheet& sheet, const QString& path, const NAudioContent& content);
    // Opens the files with sound that a list names. isUsed: which ones. files: where they are added
    [[nodiscard]] static NArchiveReaderPtr Open(const NFileReaderPtr& file, const NCueSheet& sheet, const std::vector<bool>& isUsed, NTrackFiles& files);
};

}
