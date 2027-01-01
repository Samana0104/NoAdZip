#include "NFlashLayout.h"

#include "NCrc32.h"

namespace NoAdZip
{

namespace
{

constexpr QLatin1StringView ERASE_SLOT{ "eraseSize" };

struct NSize
{
    QLatin1String name;
    quint32 size;
};

constexpr std::array SIZES{
    NSize{ QLatin1String("128K"), 128 * 1024 },
    NSize{ QLatin1String("16K"), 16 * 1024 },
    NSize{ QLatin1String("64K"), 64 * 1024 },
    NSize{ QLatin1String("256K"), 256 * 1024 },
    NSize{ QLatin1String("512K"), 512 * 1024 },
    NSize{ QLatin1String("1M"), 1024 * 1024 },
};

constexpr QLatin1StringView PAGE_SLOT{ "pageSize" };
constexpr std::array PAGES{
    NSize{ QLatin1String("2048"), 2048 },
    NSize{ QLatin1String("512"), 512 },
    NSize{ QLatin1String("4096"), 4096 },
    NSize{ QLatin1String("8192"), 8192 },
    NSize{ QLatin1String("NOR"), 8 }, // the smallest size that UBIFS can use
};

[[nodiscard]] QStringList GetNames(std::span<const NSize> sizes)
{
    QStringList names;
    for(const NSize& item : sizes)
    {
        names.push_back(item.name);
    }
    return names;
}

}

NPackSlot NFlashLayout::GetEraseSlot()
{
    return { ERASE_SLOT, NSlotKind::CHOICE, {}, false, GetNames(SIZES), SIZES.front().name };
}

quint32 NFlashLayout::ReadEraseSize(const NPackJob& job)
{
    const auto found = std::ranges::find(SIZES, job.values.value(ERASE_SLOT), &NSize::name);
    return found != SIZES.end() ? found->size : SIZES.front().size;
}

NPackSlot NFlashLayout::GetPageSlot()
{
    return { PAGE_SLOT, NSlotKind::CHOICE, {}, false, GetNames(PAGES), PAGES.front().name };
}

NFlashLayout::NFlash NFlashLayout::ReadFlash(const NPackJob& job)
{
    constexpr quint32 HEADER_SIZE = 64;
    constexpr quint32 MIN_PAGES = 8;
    const auto found = std::ranges::find(PAGES, job.values.value(PAGE_SLOT), &NSize::name);
    NFlash flash;
    flash.eraseSize = ReadEraseSize(job);
    flash.pageSize = std::min(found != PAGES.end() ? found->size : PAGES.front().size, flash.eraseSize / MIN_PAGES / 2);
    flash.dataStart = std::max(flash.pageSize, HEADER_SIZE) * 2;
    return flash;
}

quint32 NFlashLayout::GetSum(std::span<const quint8> data, quint32 start)
{
    return ~NCrc32::Update(~start, data.data(), data.size());
}

void NFlashLayout::WriteEmpty(NByteSink& sink, quint64 size)
{
    constexpr quint64 PART = 64 * 1024;
    const std::vector<quint8> bytes(static_cast<size_t>(std::min(size, PART)), 0xFF);
    while(size > 0)
    {
        const size_t part = static_cast<size_t>(std::min(size, PART));
        sink.Write(bytes.data(), part);
        size -= part;
    }
}

}
