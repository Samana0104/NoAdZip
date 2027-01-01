#pragma once

#include "NArchiveError.h"
#include "NSoundTags.h"

namespace NoAdZip
{

// Writes what a sound file says about itself, in the ways of the different formats.
class NTagBuilder final
{
public:
    NTagBuilder() = delete;

    // ID3 of version 2.4, with its header. Empty if there is nothing to say
    [[nodiscard]] static QByteArray MakeId3(const NSoundTags& tags);
    // The texts that WAV files have a place for, as the content of a LIST part. Empty if there are none
    [[nodiscard]] static QByteArray MakeWavTexts(const NSoundTags& tags);
    // The list of FLAC and Ogg files. cue: a list of tracks, which can be empty. hasPictures: also puts the pictures into it, as texts
    [[nodiscard]] static QByteArray MakeVorbis(const NSoundTags& tags, const QString& cue, bool hasPictures);
    // The tag at the end of Monkey's Audio, WavPack, and others. cue: as above. Empty if there is nothing to say
    [[nodiscard]] static QByteArray MakeApe(const NSoundTags& tags, const QString& cue);
    // The block of FLAC files
    [[nodiscard]] static QByteArray MakeFlacPicture(const NSoundTags::NPicture& picture);
    // Such as "image/png"
    [[nodiscard]] static QString GetImageType(const QByteArray& picture);
};

}
