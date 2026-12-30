#pragma once

#include <QByteArray>

#include "NByteSource.h"

namespace NoAdZip
{

// Reads bytes that are already in memory.
class NMemorySource final : public NByteSource
{
public:
    explicit NMemorySource(QByteArray data);

    [[nodiscard]] size_t Read(quint8* out, size_t size) override;
    [[nodiscard]] bool IsReady() const override;

private:
    QByteArray data;
    size_t pos = 0;
};

}
