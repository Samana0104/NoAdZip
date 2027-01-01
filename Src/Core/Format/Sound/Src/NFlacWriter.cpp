#include "NFlacWriter.h"

#include <QCryptographicHash>
#include <QFileInfo>

#include "NByteBuilder.h"
#include "NFlacFrame.h"
#include "NFlacPacker.h"
#include "NSoundInput.h"
#include "NSoundPacker.h"
#include "NTagBuilder.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 MAGIC_SIZE = 4;
constexpr quint64 BLOCK_HEAD_SIZE = 4;
constexpr quint32 MAX_RATE = (1U << 20) - 1;

enum NBlockKind : quint8
{
    INFO = 0,
    PLACES = 3,
    TEXTS = 4,
    PICTURE = 6
};

void AddBlock(NByteBuilder& bytes, NBlockKind kind, bool isLast, const QByteArray& data)
{
    constexpr quint32 LAST_FLAG = 0x80;
    constexpr qsizetype MAX_BLOCK_SIZE = (1 << 24) - 1;
    if(data.size() > MAX_BLOCK_SIZE)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    bytes.AddBe((quint32{ kind } | (isLast ? LAST_FLAG : 0)) << 24 | static_cast<quint32>(data.size()));
    bytes.AddBytes(data);
}

// The first block. sizes: of all frames
[[nodiscard]] QByteArray MakeInfo(const NSoundInput& sound, const std::vector<quint32>& sizes, const QByteArray& checksum)
{
    constexpr quint64 MAX_COUNT = (1ULL << 36) - 1;
    const NSoundFormat& format = sound.GetFormat();
    const quint32 smallest = sizes.empty() ? 0 : std::ranges::min(sizes);
    const quint32 largest = sizes.empty() ? 0 : std::ranges::max(sizes);
    const quint64 count = sound.GetCount() > MAX_COUNT ? 0 : sound.GetCount();
    NByteBuilder info;
    info.AddBe(static_cast<quint16>(NFlacPacker::BLOCK_SIZE));
    info.AddBe(static_cast<quint16>(NFlacPacker::BLOCK_SIZE));
    info.AddBe(static_cast<quint16>(smallest >> 8));
    info.AddBe(smallest << 24 | largest);
    info.AddBe(quint64{ format.rate } << 44 | quint64{ format.channels - 1 } << 41 | quint64{ format.GetSampleSize() * 8 - 1 } << 36 | count);
    info.AddBytes(checksum);
    const QByteArray bytes(reinterpret_cast<const char*>(info.GetBytes().data()), static_cast<qsizetype>(info.GetBytes().size()));
    return bytes;
}

// The frames that the table of places lists: one for every ten seconds
[[nodiscard]] std::vector<quint64> ChoosePlaces(const NSoundInput& sound)
{
    constexpr quint64 SECONDS = 10;
    constexpr quint64 MAX_PLACES = 100'000;
    const quint64 distance = std::max<quint64>({ 1, quint64{ sound.GetFormat().rate } * SECONDS / NFlacPacker::BLOCK_SIZE, sound.GetCount() / NFlacPacker::BLOCK_SIZE / MAX_PLACES });
    std::vector<quint64> frames;
    for(quint64 frame = 0; frame * NFlacPacker::BLOCK_SIZE < sound.GetCount(); frame += distance)
    {
        frames.push_back(frame);
    }
    return frames;
}

[[nodiscard]] QByteArray MakePlaces(const std::vector<quint64>& frames, const std::vector<quint32>& sizes, quint64 count)
{
    NByteBuilder table;
    quint64 pos = 0;
    quint64 next = 0;
    for(const quint64 frame : frames)
    {
        for(; next < frame; next++)
        {
            pos += sizes.empty() ? 0 : sizes[static_cast<size_t>(next)];
        }
        const quint64 start = frame * NFlacPacker::BLOCK_SIZE;
        table.AddBe(start);
        table.AddBe(pos);
        table.AddBe(static_cast<quint16>(std::min<quint64>(NFlacPacker::BLOCK_SIZE, count - start)));
    }
    const QByteArray bytes(reinterpret_cast<const char*>(table.GetBytes().data()), static_cast<qsizetype>(table.GetBytes().size()));
    return bytes;
}

}

QStringList NFlacWriter::GetSuffixes() const
{
    return { QStringLiteral("flac") };
}

QList<NPackSlot> NFlacWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    const QList<NPackSlot> places = NSoundInput::GetSlots();
    return places;
}

void NFlacWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    constexpr unsigned MAX_BITS = 32;
    constexpr qsizetype CHECKSUM_SIZE = 16;
    const NSoundInput sound(job, input);
    NSoundPacker::CheckFormat(sound, NFlacFrame::MAX_CHANNELS, MAX_BITS, job.suffix);
    const NSoundFormat& format = sound.GetFormat();
    if(format.rate > MAX_RATE)
    {
        ThrowUnsupported(QStringLiteral("flac: %1 Hz").arg(format.rate));
    }

    const std::vector<quint64> frames = ChoosePlaces(sound);
    const QByteArray info = MakeInfo(sound, {}, QByteArray(CHECKSUM_SIZE, '\0'));
    const QByteArray places = MakePlaces(frames, {}, sound.GetCount());
    const std::vector<NSoundTags::NPicture>& pictures = sound.GetTags().GetPictures();
    NByteBuilder head;
    head.AddBytes(QByteArrayLiteral("fLaC"));
    AddBlock(head, INFO, false, info); // the numbers come last
    if(!places.isEmpty())
    {
        AddBlock(head, PLACES, false, places);
    }
    const QByteArray texts = NTagBuilder::MakeVorbis(sound.GetTags(), sound.MakeCue(QFileInfo(out.GetPath()).fileName()), false);
    AddBlock(head, TEXTS, pictures.empty(), texts);
    for(const NSoundTags::NPicture& picture : pictures)
    {
        AddBlock(head, PICTURE, &picture == &pictures.back(), NTagBuilder::MakeFlacPicture(picture));
    }
    out.Write(head.GetBytes());

    // The checksum is made of the samples as they come out again: with a sign, and the lowest byte first.
    QCryptographicHash checksum(QCryptographicHash::Md5);
    NSoundFormat signedFormat = format;
    signedFormat.bits = format.GetSampleSize() * 8;
    std::vector<quint8> bytes;
    const NFlacPacker packer(format, job.level);
    const std::vector<quint32> sizes = NSoundPacker::Run(
        sound, NFlacPacker::BLOCK_SIZE, [&packer](std::span<const qint32> samples, quint64 number)
        {
            std::vector<quint8> packed = packer.Pack(samples, number);
            return packed;
        },
        [&](std::span<const qint32> samples)
        {
            bytes.clear();
            NSampleSource::Store(samples, signedFormat, bytes);
            if(signedFormat.bits == 8)
            {
                std::ranges::copy(samples, bytes.begin());
            }
            checksum.addData(QByteArrayView(bytes));
        },
        out);
    const QByteArray newInfo = MakeInfo(sound, sizes, checksum.result());
    const QByteArray newPlaces = MakePlaces(frames, sizes, sound.GetCount());
    out.WriteAt(MAGIC_SIZE + BLOCK_HEAD_SIZE, std::span(reinterpret_cast<const quint8*>(newInfo.constData()), static_cast<size_t>(newInfo.size())));
    out.WriteAt(MAGIC_SIZE + 2 * BLOCK_HEAD_SIZE + static_cast<quint64>(newInfo.size()), std::span(reinterpret_cast<const quint8*>(newPlaces.constData()), static_cast<size_t>(newPlaces.size())));
}

}
