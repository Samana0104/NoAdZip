#include "NSystemMemory.h"

#ifdef Q_OS_WIN
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace NoAdZip
{

quint64 NSystemMemory::GetSize()
{
    constexpr quint64 UNKNOWN_SIZE = 2ULL * 1024 * 1024 * 1024;
    quint64 size = UNKNOWN_SIZE;
#ifdef Q_OS_WIN
    MEMORYSTATUSEX status{};
    status.dwLength = sizeof(status);
    if(GlobalMemoryStatusEx(&status) != 0)
    {
        size = status.ullTotalPhys;
    }
#else
    const long pageCount = sysconf(_SC_PHYS_PAGES);
    const long pageSize = sysconf(_SC_PAGE_SIZE);
    if(pageCount > 0 && pageSize > 0)
    {
        size = static_cast<quint64>(pageCount) * static_cast<quint64>(pageSize);
    }
#endif
    return size;
}

}
