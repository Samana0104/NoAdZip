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
    // Such as "image/png"
    [[nodiscard]] static QString GetImageType(const QByteArray& picture);
};

}
