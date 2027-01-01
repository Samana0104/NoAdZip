#pragma once

#include <QCryptographicHash>
#include <QList>

#include "NPackInput.h"

namespace NoAdZip
{

// Joins files to a cpio archive in the "newc" form, which Linux uses. items and input have to live as long as this.
class NCpioSource final : public NByteSource
{
public:
    NCpioSource(const QList<NPackItem>& items, const NPackInput& input);

    [[nodiscard]] size_t Read(quint8* out, size_t size) override;

    // How much was read
    [[nodiscard]] quint64 GetPos() const;
    // The SHA-256 of all files that were read, in the order of the items. Empty for those without data
    [[nodiscard]] const std::vector<QByteArray>& GetHashes() const;

    // The type and the permissions of Unix
    [[nodiscard]] static quint32 GetMode(const NPackItem& item);

private:
    void AddHeader(const QByteArray& name, const NPackItem* item, quint32 number);
    void Align();

    const QList<NPackItem>& items;
    const NPackInput& input;
    qsizetype nextItem = 0;
    QCryptographicHash hash{ QCryptographicHash::Sha256 };
    std::vector<QByteArray> hashes;
    NSourcePtr current; // the data of the current file
    QByteArray pending; // a header, or padding
    qsizetype pendingPos = 0;
    quint64 writtenSize = 0;
    bool isEndAdded = false;
};

}
