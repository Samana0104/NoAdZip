#pragma once

#include "NByteSource.h"
#include "NInputBuffer.h"

namespace NoAdZip
{

// The bytes that the fuzzer made up. The first ones choose the settings of a decoder, the others are its packed data.
class NFuzzInput final
{
public:
    NFuzzInput(const quint8* data, size_t size);

    // Returns 0 if there are no bytes left.
    [[nodiscard]] quint8 TakeByte();
    [[nodiscard]] size_t GetLeft() const;
    // Everything that is left
    [[nodiscard]] NInputPtr MakeInput() const;

    // Unpacks with the source that make returns, and drops the data. Errors that the app reports to the user are fine.
    static void Drain(const std::function<NSourcePtr()>& make);
    static void Drain(NByteSource& source);

private:
    std::span<const quint8> data;
};

}
