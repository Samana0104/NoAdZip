#pragma once

#include <QStringList>

#include "NBlockEncoder.h"
#include "NPackLevel.h"

namespace NoAdZip
{

// The formats that pack one stream, by the extension of their files
class NStreamEncoder final
{
public:
    NStreamEncoder() = delete;

    // "gz", "xz" and so on
    [[nodiscard]] static QStringList GetSuffixes();
    // Returns nullptr for unknown extensions. An empty extension stores the data as it is.
    [[nodiscard]] static NBlockEncoderPtr Make(const QString& suffix, NPackLevel level);
};

}
