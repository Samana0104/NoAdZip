#include "NCpioWriter.h"

#include "NCpioSource.h"
#include "NParallelEncoder.h"
#include "NStreamEncoder.h"

namespace NoAdZip
{

QStringList NCpioWriter::GetSuffixes() const
{
    const QString plain = QStringLiteral("cpio");
    QStringList suffixes{ plain };
    for(const QString& packer : NStreamEncoder::GetSuffixes())
    {
        suffixes << plain + QLatin1Char('.') + packer;
    }
    return suffixes;
}

void NCpioWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    const NBlockEncoderPtr encoder = NStreamEncoder::Make(job.suffix.section(QLatin1Char('.'), 1), job.level);
    encoder->SetMonitor(input.GetMonitor());
    NCpioSource source(job.items, input);
    NParallelEncoder::Run(source, *encoder, out);
}

}
