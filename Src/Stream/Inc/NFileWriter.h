#pragma once

#include <QSaveFile>

#include "NByteSink.h"

namespace NoAdZip
{

// Writes a new archive file. An older file with the same name stays until the new one is complete.
class NFileWriter final : public NByteSink
{
public:
    explicit NFileWriter(const QString& path);

    using NByteSink::Write;
    void Write(const quint8* data, size_t size) override;
    // Replaces data that was written before.
    void WriteAt(quint64 offset, std::span<const quint8> data);
    [[nodiscard]] quint64 GetPos() const;

    // Without this, the file is dropped.
    void Commit();

private:
    [[noreturn]] void ThrowFailed() const;

    QSaveFile file;
    quint64 pos = 0;
};

}
