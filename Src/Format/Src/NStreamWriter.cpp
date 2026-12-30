#include "NStreamWriter.h"

#include "NDeflateEncoder.h"
#include "NParallelEncoder.h"
#include "NStreamEncoder.h"
#include "NTimeEncoder.h"

namespace NoAdZip
{

QStringList NStreamWriter::GetSuffixes() const
{
    const QStringList suffixes = NStreamEncoder::GetSuffixes();
    return suffixes;
}

bool NStreamWriter::CanPackMany() const
{
    return false;
}

bool NStreamWriter::CanEncrypt() const
{
    return false;
}

void NStreamWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    const NPackItem& item = job.items.first();
    NBlockEncoderPtr encoder;
    if(job.suffix == QLatin1StringView("gz"))
    {
        // The name and the time have a place in the header.
        const qint64 modified = NTimeEncoder::ToUnix(item.modified);
        const bool isInRange = modified > 0 && modified <= std::numeric_limits<quint32>::max();
        encoder = std::make_unique<NGzipEncoder>(job.level, item.path.toUtf8(), isInRange ? static_cast<quint32>(modified) : 0);
    }
    else
    {
        encoder = NStreamEncoder::Make(job.suffix, job.level);
    }
    encoder->SetMonitor(input.GetMonitor());
    const NSourcePtr source = input.Open(item);
    NParallelEncoder::Run(*source, *encoder, out);
}

}
