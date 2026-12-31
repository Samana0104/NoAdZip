#include "NPackInput.h"

#include <QDir>
#include <QFile>

#include "NArchiveError.h"
#include "NMemorySource.h"

namespace NoAdZip
{

namespace
{

class NDiskSource final : public NByteSource
{
public:
    NDiskSource(const NPackItem& item, const NPackMonitor& monitor)
        : file(item.source)
        , leftSize(item.size)
        , monitor(monitor)
    {
        if(!this->file.open(QIODevice::ReadOnly | QIODevice::Unbuffered))
        {
            ThrowFailed();
        }
    }

    [[nodiscard]] size_t Read(quint8* out, size_t size) override
    {
        constexpr size_t MAX_STEP = 1024 * 1024; // so that canceling does not take long
        const size_t wanted = static_cast<size_t>(std::min<quint64>(std::min(size, MAX_STEP), this->leftSize));
        if(wanted == 0)
        {
            return 0;
        }
        const qint64 count = this->file.read(reinterpret_cast<char*>(out), static_cast<qint64>(wanted));
        if(count <= 0)
        {
            ThrowFailed(); // shorter than before
        }
        this->leftSize -= static_cast<quint64>(count);
        this->monitor.Advance(0); // it only counts what is packed
        return static_cast<size_t>(count);
    }

private:
    [[noreturn]] void ThrowFailed() const
    {
        throw NArchiveError(NArchiveErrorKind::READ_FAILED, QDir::toNativeSeparators(this->file.fileName()));
    }

    QFile file;
    quint64 leftSize;
    const NPackMonitor& monitor;
};

}

NPackInput::NPackInput(const NPackMonitor& monitor)
    : monitor(monitor)
{
}

const NPackMonitor& NPackInput::GetMonitor() const
{
    return this->monitor;
}

NSourcePtr NPackInput::Open(const NPackItem& item) const
{
    NSourcePtr source;
    if(item.IsLink())
    {
        source = std::make_unique<NMemorySource>(item.linkTarget.toUtf8());
    }
    else
    {
        source = std::make_unique<NDiskSource>(item, this->monitor);
    }
    return source;
}

quint64 NPackInput::GetSize(const NPackItem& item)
{
    quint64 size = item.isDirectory ? 0 : item.size;
    if(item.IsLink())
    {
        size = static_cast<quint64>(item.linkTarget.toUtf8().size());
    }
    return size;
}

}
