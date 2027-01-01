#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// What the images for flash memory have in common. Such memory can only be erased in large blocks, and is all ones then.
class NFlashLayout final
{
public:
    NFlashLayout() = delete;

    // The size of a block that is erased at once
    [[nodiscard]] static NPackSlot GetEraseSlot();
    [[nodiscard]] static quint32 ReadEraseSize(const NPackJob& job);
    struct NFlash
    {
        quint32 eraseSize = 0;
        quint32 pageSize = 0;  // that is written at once
        quint32 dataStart = 0; // in each erase block of UBI, behind its two headers
    };
    // The size of what is written at once. NOR memories write single bytes.
    [[nodiscard]] static NPackSlot GetPageSlot();
    [[nodiscard]] static NFlash ReadFlash(const NPackJob& job);
    // CRC-32 as the Linux kernel uses it here, without the inversion at the end. start: what the kernel starts with
    [[nodiscard]] static quint32 GetSum(std::span<const quint8> data, quint32 start);
    static void WriteEmpty(NByteSink& sink, quint64 size);
};

}
