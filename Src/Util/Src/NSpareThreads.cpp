#include "NSpareThreads.h"

#include <QThreadPool>

namespace NoAdZip
{

NSpareThreads::NBusy::NBusy()
{
    busyCount++;
}

NSpareThreads::NBusy::~NBusy()
{
    busyCount--;
}

bool NSpareThreads::TryStart(std::function<void()> work)
{
    const size_t oldCount = busyCount++;
    const bool isFree = oldCount < GetMaxCount();
    if(isFree)
    {
        QThreadPool::globalInstance()->start([work = std::move(work)]
                                             {
                                                 work();
                                                 busyCount--;
                                             });
    }
    else
    {
        busyCount--;
    }
    return isFree;
}

size_t NSpareThreads::GetMaxCount()
{
    const size_t count = std::max(1U, std::thread::hardware_concurrency());
    return count;
}

}
