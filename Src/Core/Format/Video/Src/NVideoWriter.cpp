#include "NVideoWriter.h"

#include "NVideoFrames.h"
#include "NVideoParts.h"

namespace NoAdZip
{

namespace
{

[[nodiscard]] bool CanWriteFrames(const QString& suffix)
{
    return suffix == QStringLiteral("mp4") || suffix == QStringLiteral("mov") || suffix == QStringLiteral("qt") || suffix == QStringLiteral("m4v");
}

}

QStringList NVideoWriter::GetSuffixes() const
{
    const QStringList suffixes = NVideoParts::GetSuffixes();
    return suffixes;
}

QList<NPackSlot> NVideoWriter::GetSlots(const QString& suffix) const
{
    QList<NPackSlot> places;
    if(CanWriteFrames(suffix) || suffix == QStringLiteral("mkv"))
    {
        places = NVideoFrames::GetSlots();
    }
    else
    {
        places << NVideoParts::GetSlot(suffix != QStringLiteral("webm"));
    }
    if(suffix == QStringLiteral("mkv") || suffix == QStringLiteral("webm"))
    {
        places << NPackSlot{ NVideoFrames::IVF, NSlotKind::ONE_FILE, { QStringLiteral("*.ivf") }, false, {}, {} };
    }
    return places;
}

void NVideoWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    if(!NVideoParts::HasParts(job) && (job.suffix == QStringLiteral("mkv") || job.suffix == QStringLiteral("webm")))
    {
        NVideoFrames::WriteMatroska(job, input, out);
    }
    else if(!NVideoParts::HasParts(job) && CanWriteFrames(job.suffix))
    {
        NVideoFrames::WriteMovie(job, input, out);
    }
    else
    {
        if(job.FindFile(NVideoFrames::FRAMES) || job.FindFile(NVideoFrames::RATE) || job.FindFile(NVideoFrames::IVF))
        {
            ThrowUnsupported(job.suffix);
        }
        NVideoParts::Restore(job, input, out);
    }
}

}
