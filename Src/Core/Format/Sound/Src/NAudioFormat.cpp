#include "NAudioFormat.h"

#include <QFileInfo>

#include "NAacFormat.h"
#include "NAdxFormat.h"
#include "NAlbumFiles.h"
#include "NCafFormat.h"
#include "NCueSheet.h"
#include "NDsdFormat.h"
#include "NFlacFormat.h"
#include "NHcaFormat.h"
#include "NMonkeyFormat.h"
#include "NMp4Format.h"
#include "NMpegFormat.h"
#include "NOggFormat.h"
#include "NShortenFormat.h"
#include "NTtaFormat.h"
#include "NWaveFormat.h"
#include "NWavpackFormat.h"
#include "NWwiseFormat.h"

namespace NoAdZip
{

NArchiveReaderPtr NAudioFormat::Open(const NFileReaderPtr& file) const
{
    NAudioContent content = ReadContent(file);
    // The names of the tracks are often in a list next to the file.
    const QString cue = content.tags.GetCue().isEmpty() ? NCueSheet::FindNeighbor(file->GetPath()) : content.tags.GetCue();
    const std::vector<NSoundTrack> listed = NAlbumFiles::FindTracks(NCueSheet::Parse(cue), file->GetPath(), content);
    content.tracks = listed.size() > 1 ? listed : content.tracks;
    const QString name = QFileInfo(file->GetPath()).completeBaseName();
    auto reader = std::make_unique<NPackedReader>();
    if(content.sound)
    {
        std::vector<NSoundTrack> tracks = content.tracks;
        const quint32 rate = content.sound->format.rate;
        for(const NSoundTags::NChapter& chapter : content.tags.GetChapters())
        {
            if(content.tracks.empty())
            {
                tracks.push_back({ static_cast<int>(tracks.size()) + 1, chapter.title, static_cast<quint64>(std::max(chapter.seconds, 0.0) * rate) });
            }
        }
        NSoundFiles::Add(*reader, name, *content.sound, tracks);
    }
    if(content.dsd)
    {
        NDsdFile::Add(*reader, name, *content.dsd, content.tracks);
    }
    content.tags.AddFiles(*reader, file, name);
    if(reader->GetEntries().isEmpty())
    {
        ThrowUnsupported(content.codec);
    }
    return reader;
}

std::optional<NAudioContent> NAudioFormat::Find(const NFileReaderPtr& file)
{
    static const std::array<std::unique_ptr<const NAudioFormat>, 15> FORMATS{ std::make_unique<NCafFormat>(), std::make_unique<NAdxFormat>(), std::make_unique<NHcaFormat>(), std::make_unique<NDsdFormat>(), std::make_unique<NFlacFormat>(), std::make_unique<NMonkeyFormat>(), std::make_unique<NMp4Format>(), std::make_unique<NOggFormat>(), std::make_unique<NShortenFormat>(), std::make_unique<NTtaFormat>(), std::make_unique<NWwiseFormat>(), std::make_unique<NWaveFormat>(), std::make_unique<NWavpackFormat>(), std::make_unique<NMpegFormat>(), std::make_unique<NAacFormat>() };
    const auto found = std::ranges::find_if(FORMATS, [&file](const std::unique_ptr<const NAudioFormat>& format)
                                            {
                                                return format->IsMatch(*file);
                                            });
    return found == FORMATS.end() ? std::nullopt : std::optional((*found)->ReadContent(file));
}

}
