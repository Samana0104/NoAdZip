#pragma once

#include <QByteArray>

#include "NCabFolder.h"

namespace NoAdZip
{

// Joins the data blocks of a folder and checks them.
class NCabBlockSource final : public NByteSource
{
public:
    NCabBlockSource(NFileReaderPtr file, std::shared_ptr<const NCabFolder> folder);

    [[nodiscard]] size_t Read(quint8* out, size_t size) override;

private:
    void ReadBlock();

    NFileReaderPtr file;
    std::shared_ptr<const NCabFolder> folder;
    size_t segment = 0;
    quint32 blockIndex = 0; // in the segment
    quint64 offset = 0;
    QByteArray block;
    qsizetype readPos = 0;
};

}
