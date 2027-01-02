#pragma once

#include <QList>

#include "NPackInput.h"

namespace NoAdZip
{

// Joins files to a tar archive (POSIX pax). items and input have to live as long as this.
class NTarSource final : public NByteSource
{
public:
    NTarSource(const QList<NPackItem>& items, const NPackInput& input);

    [[nodiscard]] size_t Read(quint8* out, size_t size) override;
    [[nodiscard]] std::optional<NTakenPart> Take(size_t size) override;

private:
    static constexpr size_t BLOCK_SIZE = 512;

    void StartNext();
    void AddHeader(const QByteArray& name, const QByteArray& linkTarget, quint64 size, qint64 modified, quint32 mode, char type);
    // Adds a header with values that do not fit into the normal one.
    void AddExtended(const QByteArray& records);

    const QList<NPackItem>& items;
    const NPackInput& input;
    qsizetype nextItem = 0;
    NPackInput::NReadPart current; // the data of the current file
    quint64 currentPos = 0;
    quint64 currentSize = 0;
    QByteArray pending; // headers and padding that come before the data
    qsizetype pendingPos = 0;
    quint64 writtenSize = 0;
    bool isEndAdded = false;
};

}
