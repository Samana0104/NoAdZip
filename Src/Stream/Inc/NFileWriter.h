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
    // Shows all data that is written from now on, for a signature. nullptr ends this. Data must not be replaced meanwhile.
    void SetWatcher(std::function<void(std::span<const quint8>)> newWatcher);

    // Some formats consist of several files. Makes another one with the same name, but with this extension.
    // Throws WRITE_FAILED if there is one already, unless the main file is replaced too.
    [[nodiscard]] NFileWriter& AddNeighbor(const QString& suffix);
    [[nodiscard]] QString GetPath() const;

    // Without this, the file is dropped. Also for the neighbors.
    void Commit();

private:
    [[noreturn]] void ThrowFailed() const;

    QSaveFile file;
    std::vector<std::unique_ptr<NFileWriter>> neighbors;
    std::function<void(std::span<const quint8>)> watcher;
    quint64 pos = 0;
};

}
