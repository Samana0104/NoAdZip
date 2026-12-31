#include "NChdFormat.h"

#include "NCdSector.h"
#include "NChdImage.h"
#include "NDiscTracks.h"
#include "NDiskVolumes.h"

namespace NoAdZip
{

namespace
{

// The descriptions look like "TRACK:1 TYPE:MODE1_RAW FRAMES:300 PREGAP:150".
[[nodiscard]] QMap<QByteArray, QByteArray> ReadFields(const QByteArray& note)
{
    QMap<QByteArray, QByteArray> fields;
    for(const QByteArray& field : note.split('\0').constFirst().split(' '))
    {
        const qsizetype colon = field.indexOf(':');
        if(colon > 0)
        {
            fields.insert(field.first(colon), field.sliced(colon + 1));
        }
    }
    return fields;
}

[[nodiscard]] quint32 GetSectorSize(const QByteArray& type)
{
    static const QMap<QByteArray, quint32> SIZES{ { "MODE1", 2048 }, { "MODE1/2048", 2048 }, { "MODE2_FORM1", 2048 }, { "MODE2/2048", 2048 }, { "MODE2", 2336 }, { "MODE2/2336", 2336 }, { "MODE2_FORM_MIX", 2336 } };
    const quint32 size = SIZES.value(type, NCdSector::SIZE);
    return size;
}

}

QStringList NChdFormat::GetSuffixes() const
{
    return { QStringLiteral("chd") };
}

bool NChdFormat::IsMatch(const NFileReader& file) const
{
    return file.Peek(0, 8) == "MComprHD";
}

NArchiveReaderPtr NChdFormat::Open(const NFileReaderPtr& file) const
{
    constexpr quint64 TRACK_ALIGNMENT = 4; // sectors
    const auto image = std::make_shared<const NChdImage>(file);
    const NFileReaderPtr data = NChdImage::Open(image);
    std::vector<NDiscTrack> tracks;
    quint64 discPosition = 0;
    quint64 filePosition = 0;
    for(const auto& [name, note] : image->GetNotes())
    {
        if(name != "CHT2" && name != "CHTR" && name != "CHGD")
        {
            continue;
        }
        const QMap<QByteArray, QByteArray> fields = ReadFields(note);
        const QByteArray type = fields.value("TYPE");
        NDiscTrack track;
        track.number = fields.value("TRACK").toInt();
        track.isAudio = type == "AUDIO";
        track.count = fields.value("FRAMES").toUInt();
        track.sectorSize = GetSectorSize(type);
        track.step = NChdImage::FRAME_SIZE;
        track.isBigEndian = true;
        const quint64 pause = fields.value("PREGAP").toUInt();
        if(fields.value("PGTYPE").startsWith('V'))
        {
            track.pauseCount = std::min(pause, track.count); // it is in the image
        }
        else if(name != "CHGD")
        {
            discPosition += pause;
        }
        track.start = discPosition;
        track.offset = filePosition * NChdImage::FRAME_SIZE;
        discPosition += track.count + fields.value("POSTGAP").toUInt();
        filePosition += (track.count + TRACK_ALIGNMENT - 1) / TRACK_ALIGNMENT * TRACK_ALIGNMENT;
        track.count -= std::min<quint64>(track.count, fields.value("PAD").toUInt());
        tracks.push_back(track);
    }
    NArchiveReaderPtr reader = tracks.empty() ? NDiskVolumes::OpenDisk(data, std::nullopt) : NDiscTracks::Open(data, std::move(tracks));
    return reader;
}

}
