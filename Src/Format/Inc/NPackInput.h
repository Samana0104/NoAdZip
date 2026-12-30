#pragma once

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
    // Writers have to pass this on to their encoders, or report what they packed.
    [[nodiscard]] const NPackMonitor& GetMonitor() const;
    // The size of the data that Open gives
    [[nodiscard]] static quint64 GetSize(const NPackItem& item);

private:
    const NPackMonitor& monitor;
};

}
