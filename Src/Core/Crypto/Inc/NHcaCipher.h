#pragma once

#include <QtTypes>

namespace NoAdZip
{

// The cipher of HCA, a codec in games with tools from CRI. Each byte stands for another one, and a key with 56 bits mixes the list.
class NHcaCipher final
{
public:
    using NTable = std::array<quint8, 256>;

    NHcaCipher() = delete;

    // Each byte stands for itself.
    [[nodiscard]] static NTable MakePlain();
    // The list that does not need a key
    [[nodiscard]] static NTable MakeFixed();
    [[nodiscard]] static NTable Make(quint64 key);
    // Packs of sounds can change the key of their files.
    [[nodiscard]] static quint64 MixKey(quint64 key, quint16 packKey);
};

}
