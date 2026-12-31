#pragma once

#include "NCompoundParser.h"

namespace NoAdZip
{

// The macros in Office documents. Their source is packed in a way of its own ([MS-OVBA]).
class NVbaProject final
{
public:
    NVbaProject() = delete;

    // project: the folder with the streams, such as "Macros/VBA/". Adds folder/Module1.bas and so on.
    static void AddMacros(NPackedReader& reader, const NCompoundStreams& streams, const QString& project, const QString& folder);
    // Throws DAMAGED.
    [[nodiscard]] static QByteArray Unpack(const QByteArray& packed);
};

}
