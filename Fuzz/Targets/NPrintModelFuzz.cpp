#include "NArchiveError.h"
#include "NPackedReader.h"
#include "NPrintModel.h"

using namespace NoAdZip;

// The XML text of a .3mf file. Every other file in the package has the same text.
extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    const QByteArray text(reinterpret_cast<const char*>(data), static_cast<qsizetype>(size));
    NPackedReader reader;
    NModelFiles files(reader);
    try
    {
        NPrintModel(files, [&text](const QString&)
                    {
                        return text;
                    })
            .AddMeshes(QStringLiteral("3d/3dmodel.model"));
        files.Finish();
    }
    catch(const NArchiveError&)
    {
        // The usual end for made-up data
    }
    return 0;
}
