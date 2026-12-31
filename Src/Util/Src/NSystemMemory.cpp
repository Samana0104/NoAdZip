#include "NSystemMemory.h"

#ifdef Q_OS_WIN
#include <windows.h>
#else
#include <unistd.h>
#endif
#ifdef Q_OS_MACOS
#include <sys/sysctl.h>
#endif
#ifdef Q_OS_LINUX
#include <QDir>
#include <QFile>
#include <QMap>
#endif

namespace NoAdZip
{

namespace
{

constexpr int LAST_LEVEL = 3;

// Returns 0 if the system does not tell.
#if defined(Q_OS_WIN)
quint64 ReadCacheSize()
{
    DWORD size = 0;
    GetLogicalProcessorInformationEx(RelationCache, nullptr, &size);
    std::vector<quint8> buffer(size);
    const auto getInfo = [&buffer](size_t offset)
    {
        return reinterpret_cast<SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(buffer.data() + offset);
    };
    quint64 cacheSize = 0;
    if(size > 0 && GetLogicalProcessorInformationEx(RelationCache, getInfo(0), &size) != 0)
    {
        for(DWORD offset = 0; offset < size; offset += getInfo(offset)->Size)
        {
            const CACHE_RELATIONSHIP& cache = getInfo(offset)->Cache;
            cacheSize += cache.Level == LAST_LEVEL ? cache.CacheSize : 0;
        }
    }
    return cacheSize;
}
#elif defined(Q_OS_LINUX)
quint64 ReadCacheSize()
{
    constexpr quint64 KIB = 1024;
    // Every processor lists its caches. The ones that share a cache have the same list of processors.
    QMap<QByteArray, quint64> caches;
    const QString root = QStringLiteral("/sys/devices/system/cpu");
    const QStringList processors = QDir(root).entryList({ QStringLiteral("cpu[0-9]*") }, QDir::Dirs);
    for(const QString& processor : processors)
    {
        const auto read = [&root, &processor](const QString& name)
        {
            QFile file(QStringLiteral("%1/%2/cache/index%3/%4").arg(root, processor).arg(LAST_LEVEL).arg(name));
            const QByteArray text = file.open(QIODevice::ReadOnly) ? file.readAll().trimmed() : QByteArray();
            return text;
        };
        const QByteArray size = read(QStringLiteral("size")); // such as 30720K
        if(size.endsWith('K') && read(QStringLiteral("level")).toInt() == LAST_LEVEL)
        {
            caches.insert(read(QStringLiteral("shared_cpu_list")), size.chopped(1).toULongLong() * KIB);
        }
    }
    const quint64 cacheSize = std::accumulate(caches.begin(), caches.end(), quint64{ 0 });
    return cacheSize;
}
#elif defined(Q_OS_MACOS)
quint64 ReadCacheSize()
{
    quint64 cacheSize = 0;
    size_t size = sizeof(cacheSize);
    const bool isKnown = sysctlbyname("hw.l3cachesize", &cacheSize, &size, nullptr, 0) == 0; // only on Intel
    return isKnown ? cacheSize : 0;
}
#else
quint64 ReadCacheSize()
{
    return 0;
}
#endif

}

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

quint64 NSystemMemory::GetCacheSize()
{
    constexpr quint64 USUAL_SIZE = 32 * 1024 * 1024;
    static const quint64 size = ReadCacheSize();
    return size > 0 ? size : USUAL_SIZE;
}

}
