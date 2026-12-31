#pragma once

#include <QByteArray>

namespace NoAdZip
{

// Makes keys from passwords. This needs a lot of memory on purpose, to make guessing expensive (RFC 7914).
class NScrypt final
{
public:
    NScrypt() = delete;

    // rounds: a power of two. blockCount: of 128 bytes each. Needs rounds * blockCount * 128 bytes of memory.
    [[nodiscard]] static QByteArray MakeKey(const QByteArray& password, const QByteArray& salt, size_t rounds, size_t blockCount, qsizetype size);
};

}
