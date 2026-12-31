#pragma once

#include "NArchiveFormat.h"
#include "NDsdFile.h"
#include "NSoundFiles.h"
#include "NSoundTags.h"

namespace NoAdZip
{

// What is in a sound file
struct NAudioContent
{
    QString codec;               // for the message if the file has nothing that this app can show
    std::optional<NSound> sound; // empty if this app cannot unpack it
    std::optional<NDsdSound> dsd;
    std::vector<NSoundTrack> tracks;
    NSoundTags tags;
};

// The base of all formats for sound. Sound that was packed without a loss comes out as WAV files, one for each track of an album.
// All files give their pictures and texts.
class NAudioFormat : public NArchiveFormat
{
public:
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const final;
    // May throw NArchiveError.
    [[nodiscard]] virtual NAudioContent ReadContent(const NFileReaderPtr& file) const = 0;

    // Opens sound that a list of tracks names. Returns nullopt if no format knows it.
    [[nodiscard]] static std::optional<NAudioContent> Find(const NFileReaderPtr& file);
};

}
