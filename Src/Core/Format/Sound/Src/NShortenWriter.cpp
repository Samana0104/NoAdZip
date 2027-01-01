#include "NShortenWriter.h"

#include <QFileInfo>

#include "NSampleReader.h"
#include "NShortenPacker.h"
#include "NSoundInput.h"
#include "NSoundPacker.h"
#include "NTagBuilder.h"

namespace NoAdZip
{

QStringList NShortenWriter::GetSuffixes() const
{
    return { QStringLiteral("shn") };
}

QList<NPackSlot> NShortenWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    const QList<NPackSlot> places = NSoundInput::GetSlots();
    return places;
}

void NShortenWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    const NSoundInput sound(job, input);
    NSoundPacker::CheckFormat(sound, NShortenPacker::MAX_CHANNELS, NShortenPacker::MAX_BITS, job.suffix);
    // What comes out is a whole WAV file.
    NShortenPacker packer(sound.GetFormat(), job.level, out);
    packer.AddText(NSoundFiles::MakeWavHead(sound.GetFormat(), sound.GetSize(), true));
    NSampleReader reader(sound.Open(), sound.GetFormat());
    while(true)
    {
        const NSampleReader::NSamples samples = reader.Read(packer.GetBlockSize());
        if(samples.empty())
        {
            break;
        }
        packer.AddBlock(samples);
    }
    packer.AddText(QByteArray(static_cast<qsizetype>(sound.GetSize() % 2), '\0')); // WAV files have an even size
    packer.Finish();
    out.Write(NTagBuilder::MakeApe(sound.GetTags(), sound.MakeCue(QFileInfo(out.GetPath()).fileName())));
}

}
