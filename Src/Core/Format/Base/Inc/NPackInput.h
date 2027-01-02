#pragma once

#include <QByteArray>

#include "NByteSink.h"
#include "NByteSource.h"
#include "NPackItem.h"
#include "NPackMonitor.h"

namespace NoAdZip
{

// Opens the files that go into a new archive. Safe to use from several threads.
class NPackInput final
{
public:
    explicit NPackInput(const NPackMonitor& monitor);

    // The source gives exactly the size of the item, or throws READ_FAILED if the file got shorter.
    [[nodiscard]] NSourcePtr Open(const NPackItem& item) const;
    // Reads any part of an item, on any thread. The file is opened when it is needed. Keep offset and size within the item.
    using NReadPart = std::function<void(quint64 offset, std::span<quint8> out)>;
    [[nodiscard]] NReadPart MakeReader(const NPackItem& item) const;
    // Writes the data as it is, and reports it to the monitor.
    void Copy(const NPackItem& item, NByteSink& sink) const;
    // Reads everything, and reports it. Throws TOO_LARGE above maxSize.
    [[nodiscard]] QByteArray Read(const NPackItem& item, quint64 maxSize = MAX_MEMORY) const;
    static constexpr quint64 MAX_MEMORY = 1024ULL * 1024 * 1024;
    // Writers have to pass this on to their encoders, or report what they packed.
    [[nodiscard]] const NPackMonitor& GetMonitor() const;
    // The size of the data that Open gives
    [[nodiscard]] static quint64 GetSize(const NPackItem& item);

private:
    const NPackMonitor& monitor;
};

}
