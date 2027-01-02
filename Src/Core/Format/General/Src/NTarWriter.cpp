#include "NTarWriter.h"

#include "NParallelEncoder.h"
#include "NStreamEncoder.h"
#include "NTarSource.h"

namespace NoAdZip
{

namespace
{

struct NTarSuffix
{
    QLatin1StringView suffix;
    QLatin1StringView packer;
};

constexpr std::array<NTarSuffix, 20> TAR_SUFFIXES{ {
    { QLatin1StringView("tar"), QLatin1StringView("") },
    { QLatin1StringView("tar.gz"), QLatin1StringView("gz") },
    { QLatin1StringView("tgz"), QLatin1StringView("gz") },
    { QLatin1StringView("tar.bz2"), QLatin1StringView("bz2") },
    { QLatin1StringView("tbz2"), QLatin1StringView("bz2") },
    { QLatin1StringView("tar.xz"), QLatin1StringView("xz") },
    { QLatin1StringView("txz"), QLatin1StringView("xz") },
    { QLatin1StringView("tar.zst"), QLatin1StringView("zst") },
    { QLatin1StringView("tzst"), QLatin1StringView("zst") },
    { QLatin1StringView("tar.lz4"), QLatin1StringView("lz4") },
    { QLatin1StringView("tar.lz"), QLatin1StringView("lz") },
    { QLatin1StringView("tar.lzma"), QLatin1StringView("lzma") },
    { QLatin1StringView("tlz"), QLatin1StringView("lzma") },
    { QLatin1StringView("tar.z"), QLatin1StringView("z") },
    { QLatin1StringView("taz"), QLatin1StringView("z") },
    { QLatin1StringView("tbz"), QLatin1StringView("bz2") },
    { QLatin1StringView("tar.br"), QLatin1StringView("br") },
    { QLatin1StringView("tar.lzo"), QLatin1StringView("lzo") },
    { QLatin1StringView("tar.sz"), QLatin1StringView("sz") },
    { QLatin1StringView("tar.lzfse"), QLatin1StringView("lzfse") },
} };

}

QStringList NTarWriter::GetSuffixes() const
{
    QStringList suffixes;
    for(const NTarSuffix& item : TAR_SUFFIXES)
    {
        suffixes << item.suffix;
    }
    return suffixes;
}

bool NTarWriter::CanPackMany() const
{
    return true;
}

bool NTarWriter::CanEncrypt() const
{
    return false;
}

void NTarWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    QString packer;
    for(const NTarSuffix& item : TAR_SUFFIXES)
    {
        if(item.suffix == job.suffix)
        {
            packer = item.packer;
        }
    }
    const NBlockEncoderPtr encoder = NStreamEncoder::Make(packer, job.level);
    encoder->SetMonitor(input.GetMonitor());
    NTarSource source(job.items, input);
    NParallelEncoder::Run(source, *encoder, out);
}

}
