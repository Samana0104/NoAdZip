#include "NFilePool.h"

#include "NOrderedPool.h"

namespace NoAdZip
{

void NFilePool::Run(const QList<NPackItem>& files, const NPackInput& input, const NPack& pack, const NUse& use)
{
    constexpr quint64 MAX_PACKED = 64ULL * 1024 * 1024; // Larger files are mostly movies and sounds, and would need much memory.
    NOrderedPool pool(std::max(1U, std::thread::hardware_concurrency()));
    for(const NPackItem& file : files)
    {
        if(NPackInput::GetSize(file) > MAX_PACKED)
        {
            pool.AddStep([&file, &use]
                         {
                             use(file, {});
                         });
            continue;
        }
        pool.Add([&file, &input, &pack, &use]
                 {
                     // The data is read again when it is stored, which is rare, so only that is reported.
                     const NSourcePtr source = input.Open(file);
                     std::vector<quint8> data(static_cast<size_t>(NPackInput::GetSize(file)));
                     source->ReadExact(data.data(), data.size());
                     auto packed = std::make_shared<std::vector<quint8>>(pack(data));
                     if(packed->size() >= data.size())
                     {
                         packed->clear();
                     }
                     else
                     {
                         input.GetMonitor().Advance(data.size());
                     }
                     return [&file, &use, packed = std::move(packed)]
                     {
                         use(file, *packed);
                     };
                 });
    }
    pool.Finish();
}

}
