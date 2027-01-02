#pragma once

#include <QByteArray>

#include "NByteSource.h"

namespace NoAdZip
{

// Data as letters without any marks, as in many web programs. Spaces and line ends do not matter.
class NBase64Source final : public NByteSource
{
public:
    explicit NBase64Source(NSourcePtr source);

    [[nodiscard]] size_t Read(quint8* out, size_t size) override;

    // True if all bytes can belong to such a text
    [[nodiscard]] static bool IsText(QByteArrayView text);

private:
    static constexpr size_t BUFFER_SIZE = 64 * 1024;

    NSourcePtr source;
    std::vector<quint8> buffer;
    QByteArray letters; // not decoded yet
    QByteArray data;
    qsizetype readPos = 0;
    bool isAtEnd = false;
};

}
