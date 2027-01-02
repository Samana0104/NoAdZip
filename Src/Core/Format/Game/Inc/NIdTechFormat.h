#pragma once

#include "NArchiveFormat.h"

namespace NoAdZip
{

// Packs of newer games with id Tech: RESOURCES and PACK with names, and STREAMDB with numbers only
class NIdTechFormat final : public NArchiveFormat
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] bool IsMatch(const NFileReader& file) const override;
    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override;

private:
    [[nodiscard]] static NArchiveReaderPtr OpenResources(const NFileReaderPtr& file);
    [[nodiscard]] static NArchiveReaderPtr OpenStreams(const NFileReaderPtr& file);
};

}
