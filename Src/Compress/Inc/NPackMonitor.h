#pragma once

#include <QtGlobal>

namespace NoAdZip
{

// Counts how much data is packed, and stops the work when the user has canceled. Safe to use from several threads.
class NPackMonitor final
{
public:
    // Called often with the number of bytes that were packed since the last call. Returns false when the user has canceled.
    using NProgress = std::function<bool(quint64 packedSize)>;

    explicit NPackMonitor(NProgress onProgress);
    NPackMonitor(const NPackMonitor&) = delete;
    NPackMonitor& operator=(const NPackMonitor&) = delete;

    // size: bytes before packing, may be 0. Throws CANCELED.
    void Advance(quint64 size) const;

private:
    NProgress onProgress;
};

}
