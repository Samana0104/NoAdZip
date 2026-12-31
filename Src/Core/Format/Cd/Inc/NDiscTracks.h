#pragma once

#include "NArchiveReader.h"
#include "NFileReader.h"

namespace NoAdZip
{

// A piece of a CD, as its image stores it
struct NDiscTrack
{
    int number = 0;
    bool isAudio = false;
    quint64 start = 0;        // sector on the disc
    quint64 pauseCount = 0;   // sectors at the start that do not belong to the content
    quint64 count = 0;        // of sectors, with the pause
    quint64 offset = 0;       // in the file
    quint32 sectorSize = 0;   // 2352 for whole sectors, 2336 without the header, or 2048 for only the data
    quint32 step = 0;         // from one sector to the next
    bool isBigEndian = false; // the sound
    QString title;            // empty if it is not known
};

// Shows the files on a CD, and its sound as WAV files. Discs of the PlayStation, Saturn, and Dreamcast are CDs like others.
class NDiscTracks final
{
public:
    NDiscTracks() = delete;

    static constexpr quint64 HIGH_DENSITY_START = 45000; // where the second part of a Dreamcast disc starts

    // Fills in the number of sectors up to end, a position in the file.
    static void SetEnd(NDiscTrack& track, quint64 end);
    [[nodiscard]] static NArchiveReaderPtr Open(const NFileReaderPtr& file, std::vector<NDiscTrack> tracks);
    // True for an image of whole sectors, which has no file system at the usual place.
    [[nodiscard]] static bool IsRaw(const NFileReader& file);
};

}
