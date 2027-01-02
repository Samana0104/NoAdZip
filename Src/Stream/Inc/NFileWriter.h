#pragma once

#include <QFileDevice>

#include "NByteSink.h"

namespace NoAdZip
{

// Writes a new archive file. An older file with the same name stays until the new one is complete.
class NFileWriter final : public NByteSink
{
public:
    explicit NFileWriter(const QString& path);
    ~NFileWriter() override;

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
    void Open();
    [[noreturn]] void ThrowFailed() const;

    // A QSaveFile to replace an older file. It waits until everything is on the disk, so that there is always one that is complete.
    // Without an older file there is nothing to lose. Then this is a file with another name, until Commit.
    std::unique_ptr<QFileDevice> file;
    QString path;
    bool isCommitted = false;
    std::vector<std::unique_ptr<NFileWriter>> neighbors;
    std::function<void(std::span<const quint8>)> watcher;
    quint64 pos = 0;
};

}
