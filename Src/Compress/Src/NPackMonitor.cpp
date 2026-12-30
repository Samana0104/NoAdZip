#include "NPackMonitor.h"

#include "NArchiveError.h"

namespace NoAdZip
{

NPackMonitor::NPackMonitor(NProgress onProgress)
    : onProgress(std::move(onProgress))
{
}

void NPackMonitor::Advance(quint64 size) const
{
    if(!this->onProgress(size))
    {
        throw NArchiveError(NArchiveErrorKind::CANCELED);
    }
}

}
