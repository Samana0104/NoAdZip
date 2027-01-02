#pragma once

#include <QByteArray>

namespace NoAdZip
{

// The method of books for Palm computers, which Kindle still uses. Each part of the text is packed on its own.
class NPalmDocBlock final
{
public:
    NPalmDocBlock() = delete;

    // Throws DAMAGED if the text gets longer than maxSize.
    [[nodiscard]] static QByteArray Unpack(QByteArrayView packed, qsizetype maxSize);
};

}
