#pragma once

#include <QtTypes>

namespace NoAdZip
{

// Restores the addresses in x86 code. The packer changes them in every block, wherever the data looks like code.
class NLzmsFilter final
{
public:
    explicit NLzmsFilter(std::span<quint8> data);

    void Run();

private:
    static constexpr qint64 USE_DISTANCE = 65535; // two uses of an address in this range look like code

    // Returns the last byte of the instruction, or the same position if there is none.
    [[nodiscard]] size_t Restore(size_t position);
    // The number of bytes before the address in an instruction, or 0
    [[nodiscard]] size_t GetOpcodeSize(size_t position) const;

    std::span<quint8> data;
    qint64 lastCode;              // where the data looked like code the last time
    std::vector<qint64> lastUses; // by the lowest bits of the target address
};

}
