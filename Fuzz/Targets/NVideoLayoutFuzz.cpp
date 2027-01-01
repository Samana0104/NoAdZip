#include "NAviFormat.h"
#include "NFuzzArchive.h"
#include "NPackedReader.h"
#include "NVectorSink.h"
#include "NVideoFormat.h"
#include "NVideoParts.h"

using namespace NoAdZip;

namespace
{

constexpr size_t MAX_SIZE = 1024 * 1024;
constexpr QLatin1StringView LAYOUT{ "layout.nazv" };

void AddItem(NPackJob& job, const QString& name, const QByteArray& data)
{
    NPackItem item = NPackItem::Make(name, data);
    item.slot = NVideoParts::GetSlot(true).key;
    job.items.push_back(std::move(item));
}

// Every successful split of a packet-based movie must reconstruct the original bytes.
bool Split(const std::span<const quint8> bytes, NPackJob& job)
{
    static const NAviFormat AVI;
    static const NVideoFormat VIDEO;
    const NFileReaderPtr file = NFuzzArchive::MakeFile(bytes);
    const NVideoKind kind = AVI.IsMatch(*file) ? NVideoKind::AVI : NVideoParts::Identify(*file);
    if(kind == NVideoKind::UNKNOWN)
    {
        return false;
    }
    const NArchiveReaderPtr reader = kind == NVideoKind::AVI ? AVI.Open(file) : VIDEO.Open(file);
    const auto* packed = dynamic_cast<const NPackedReader*>(reader.get());
    const QList<NArchiveEntry>& entries = reader->GetEntries();
    if(!packed || entries.isEmpty() || entries.first().path != LAYOUT)
    {
        return false; // a decoded image sequence
    }
    job.suffix = NVideoParts::GetSuffixes(kind).first();
    quint64 left = MAX_SIZE * 4;
    for(qsizetype index = 0; index < entries.size(); index++)
    {
        const QByteArray data = packed->ReadFile(index, left);
        left -= data.size();
        AddItem(job, entries.at(index).path, data);
    }
    return true;
}

}

extern "C" int LLVMFuzzerTestOneInput(const quint8* data, const size_t size)
{
    if(!size || size > MAX_SIZE)
    {
        return 0;
    }
    const std::span bytes(data, size);
    const NPackMonitor monitor([](quint64) { return true; });
    const NPackInput input(monitor);
    NPackJob job;
    NVectorSink output;
    bool isSplit = false;
    try
    {
        const QByteArray view = QByteArray::fromRawData(reinterpret_cast<const char*>(data), static_cast<qsizetype>(size));
        if(view.startsWith("NAZVIDEO"))
        {
            // Exercise malformed layouts separately, with bounded in-memory inputs.
            job.suffix = QStringLiteral("mp4");
            AddItem(job, LAYOUT, view);
            AddItem(job, QStringLiteral("container.bin"), QByteArrayLiteral("head"));
            AddItem(job, QStringLiteral("video.bin"), QByteArrayLiteral("\0\0\0\1data"));
        }
        else
        {
            isSplit = Split(bytes, job);
            if(!isSplit)
            {
                return 0;
            }
        }
        NVideoParts::Restore(job, input, output);
        if(isSplit && !std::ranges::equal(bytes, output.GetBytes()))
        {
            std::abort();
        }
    }
    catch(const NArchiveError&)
    {
        if(isSplit)
        {
            std::abort(); // the writer rejected the reader's own layout
        }
    }
    return 0;
}
