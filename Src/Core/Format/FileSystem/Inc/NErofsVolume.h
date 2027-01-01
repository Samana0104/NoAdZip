#pragma once

#include "NErofsImage.h"
#include "NVolume.h"

namespace NoAdZip
{

class NErofsVolume final : public NVolume
{
public:
    explicit NErofsVolume(NFileReaderPtr file);

    [[nodiscard]] static bool IsMatch(const NFileReader& file);

    [[nodiscard]] quint64 GetRoot() const override;
    [[nodiscard]] std::optional<NNode> ReadNode(quint64 id) override;
    [[nodiscard]] std::vector<NName> ReadNames(quint64 id) override;
    [[nodiscard]] NSourcePtr OpenData(quint64 id) const override;

private:
    NErofsImage image;
};

}
