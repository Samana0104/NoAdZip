#include "NMfsWriter.h"

#include "NMfsBuilder.h"

namespace NoAdZip
{

QStringList NMfsWriter::GetSuffixes() const
{
    return { QStringLiteral("mfs"), QStringLiteral("dsk") };
}

bool NMfsWriter::IsFolderRoot([[maybe_unused]] const QString& suffix) const
{
    return true;
}

void NMfsWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    NMfsBuilder(job, input, out).Write();
}

}
