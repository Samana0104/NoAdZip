#pragma once

#include <QByteArray>

namespace NoAdZip
{

// Makes keys from passwords. This needs a lot of memory on purpose, to make guessing expensive (RFC 9106).
class NArgon2 final
{
public:
    enum class NKind : quint32
    {
        DATA = 0, // The password decides which memory is read.
        INDEPENDENT = 1,
        MIXED = 2 // starts like INDEPENDENT and goes on like DATA
    };

    struct NSettings
    {
        NKind kind = NKind::MIXED;
        quint32 passes = 1;
        quint32 memory = 0; // in KB
        quint32 lanes = 1;  // that run at the same time
    };

    NArgon2() = delete;

    // size: 32, 48, or 64. Throws TOO_LARGE if this needs more memory than any program asks for.
    [[nodiscard]] static QByteArray MakeKey(const QByteArray& password, const QByteArray& salt, const NSettings& settings, qsizetype size);
};

}
