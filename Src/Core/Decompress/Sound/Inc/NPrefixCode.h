#pragma once

#include "NBitSpan.h"

namespace NoAdZip
{

// A code where frequent symbols take fewer bits. Codecs for sound have such codes in their standards, or store them.
class NPrefixCode final
{
public:
    struct NItem
    {
        quint8 length = 0; // 0 if the symbol has no code
        quint32 symbol = 0;
    };
    struct NCode
    {
        quint32 bits = 0;
        quint8 length = 0;
    };

    NPrefixCode() = default;
    // items: in the order of their codes
    explicit NPrefixCode(std::span<const NItem> items);
    // The same with the length in the upper half, and the symbol in the lower one
    explicit NPrefixCode(std::span<const quint16> items);

    // Returns NO_SYMBOL if there is no such code.
    [[nodiscard]] quint32 Read(NBitSpan& bits) const;
    [[nodiscard]] const NCode& GetCode(quint32 symbol) const;
    [[nodiscard]] bool IsEmpty() const;

    static constexpr quint32 NO_SYMBOL = 0xFFFFFFFF;

private:
    static constexpr unsigned FAST_BITS = 9;

    void Build();

    std::vector<NItem> items;
    std::vector<quint32> starts; // of each item, moved to the top of 32 bits
    std::vector<quint32> places; // of the items, by the first bits
    std::vector<NCode> codes;    // by symbol
};

}
