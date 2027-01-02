#include "NFmodWriter.h"

#include <QFileInfo>

#include "NByteBuilder.h"
#include "NPackField.h"
#include "NShortSound.h"

namespace NoAdZip
{

QStringList NFmodWriter::GetSuffixes() const
{
    return { QStringLiteral("fsb") };
}

QList<NPackSlot> NFmodWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    return { { NPackSlot::MAIN, NSlotKind::FILES, {}, true, {}, {} } };
}

void NFmodWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    constexpr quint64 UNIT = 32; // of the offsets
    constexpr quint32 VERSION = 1;
    constexpr quint32 SHORT_SAMPLES = 2;
    constexpr size_t HEAD_REST = 32;
    constexpr quint64 MAX_PLACE = (1ULL << 27) - 1;
    constexpr quint64 MAX_COUNT = (1ULL << 30) - 1;
    constexpr quint32 CHANNELS_EXTRA = 1 << 25;
    constexpr quint32 RATE_EXTRA = 2 << 25;
    constexpr quint64 OTHER_RATE = 9; // the real one follows
    QList<NPackItem> files = job.GetFiles();
    std::ranges::sort(files, {}, &NPackItem::path);
    std::vector<NShortSound> sounds;
    NByteBuilder list;
    NByteBuilder places;
    QByteArray names;
    quint64 size = 0;
    for(const NPackItem& file : files)
    {
        const NShortSound& sound = sounds.emplace_back(file);
        if(size / UNIT > MAX_PLACE || sound.GetCount() > MAX_COUNT || sound.GetChannels() > std::numeric_limits<quint8>::max())
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
        const bool hasChannels = sound.GetChannels() > 2;
        list.AddLe(quint64{ 1 } | OTHER_RATE << 1 | quint64{ sound.GetChannels() == 2 ? 1U : 0U } << 5 | size / UNIT << 7 | sound.GetCount() << 34);
        // The rate, and the number of channels if it is unusual. The first bit tells whether another one follows.
        list.AddLe(RATE_EXTRA | quint32{ sizeof(quint32) } << 1 | (hasChannels ? 1 : 0));
        list.AddLe(sound.GetRate());
        if(hasChannels)
        {
            list.AddLe(CHANNELS_EXTRA | 1 << 1);
            list.AddU8(static_cast<quint8>(sound.GetChannels()));
        }
        places.AddLe(NPackField::Fit<quint32>(static_cast<quint64>(files.size()) * sizeof(quint32) + static_cast<quint64>(names.size())));
        names += QFileInfo(file.path).completeBaseName().toUtf8() + '\0';
        size = (size + sound.GetSize() + UNIT - 1) / UNIT * UNIT;
    }
    places.AddBytes(names);
    list.Pad(sizeof(quint32));
    // The samples start at a multiple of the unit.
    constexpr size_t HEAD_SIZE = 28 + HEAD_REST;
    while((HEAD_SIZE + list.GetBytes().size() + places.GetBytes().size()) % UNIT != 0)
    {
        places.AddU8(0);
    }

    NByteBuilder head;
    head.AddBytes(QByteArrayLiteral("FSB5"));
    head.AddLe(VERSION);
    head.AddLe(NPackField::Fit<quint32>(sounds.size()));
    head.AddLe(NPackField::Fit<quint32>(list.GetBytes().size()));
    head.AddLe(NPackField::Fit<quint32>(places.GetBytes().size()));
    head.AddLe(NPackField::Fit<quint32>(size));
    head.AddLe(SHORT_SAMPLES);
    head.AddBytes(std::vector<quint8>(HEAD_REST));
    out.Write(head.GetBytes());
    out.Write(list.GetBytes());
    out.Write(places.GetBytes());
    for(const NShortSound& sound : sounds)
    {
        sound.Write(input.GetMonitor(), out);
        out.Write(std::vector<quint8>((0 - sound.GetSize()) % UNIT));
    }
}

}
