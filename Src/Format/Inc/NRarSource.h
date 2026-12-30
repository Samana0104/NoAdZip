#pragma once

#include "NKeyMaker.h"
#include "NRarDecoder.h"
#include "NRarItem.h"

namespace NoAdZip
{

// The data of files that share their state (solid), one after the other. Or of a single file
class NRarSource final : public NByteSource
{
public:
    NRarSource(NFileReaderPtr file, NKeyMakerPtr keys, std::vector<NRarItem> items);

    [[nodiscard]] size_t Read(quint8* out, size_t size) override;

    // How much memory the decoder for these files needs
    [[nodiscard]] static quint64 GetMemory(std::span<const NRarItem> items);

private:
    [[nodiscard]] static quint64 GetWindowSize(std::span<const NRarItem> items);
    [[nodiscard]] NSourcePtr OpenItem(const NRarItem& item);
    [[nodiscard]] NSourcePtr Decrypt(const NRarItem& item, NSourcePtr source);

    NFileReaderPtr file;
    NKeyMakerPtr keys;
    QByteArray hashKey; // of the current file, if its checksums are changed with a key
    std::vector<NRarItem> items;
    size_t index = 0;
    std::unique_ptr<NRarDecoder> decoder;
    int decoderVersion = 0;
    NSourcePtr current;
};

}
