#include "NGameCubeFormat.h"

#include "NDiskVolumes.h"
#include "NDolphinImage.h"
#include "NGamePack.h"
#include "NNameDecoder.h"
#include "NNestedReader.h"
#include "NProgramFile.h"
#include "NWiiDisc.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 WII_MAGIC_START = 0x18;
constexpr quint64 MAGIC_START = 0x1C;

[[nodiscard]] bool IsGameCube(const NFileReader& file)
{
    const bool isMatch = file.Peek(MAGIC_START, 4) == QByteArrayLiteral("\xC2\x33\x9F\x3D");
    return isMatch;
}

[[nodiscard]] bool IsWii(const NFileReader& file)
{
    const bool isWii = file.Peek(WII_MAGIC_START, 4) == NDolphinImage::WII_MAGIC;
    return isWii;
}

class NGameCubeParser final
{
public:
    // offsetShift: the Wii counts in units of four bytes
    NGameCubeParser(NFileReaderPtr file, unsigned offsetShift)
        : file(std::move(file))
        , offsetShift(offsetShift)
    {
    }

    [[nodiscard]] NArchiveReaderPtr Parse()
    {
        constexpr quint64 BOOT_SIZE = 0x440;
        constexpr quint64 SETTINGS_SIZE = 0x2000;
        constexpr quint64 PLACES_START = 0x420;
        NByteParser header(this->file->ReadBlock(0, BOOT_SIZE));
        header.Seek(PLACES_START);
        const quint64 programStart = ReadPlace(header);
        const quint64 listStart = ReadPlace(header);
        const quint64 listSize = ReadPlace(header);
        AddStored(QStringLiteral("sys/boot.bin"), { 0, BOOT_SIZE });
        AddStored(QStringLiteral("sys/bi2.bin"), { BOOT_SIZE, SETTINGS_SIZE });
        AddLoader(BOOT_SIZE + SETTINGS_SIZE);
        AddProgram(programStart);
        AddStored(QStringLiteral("sys/fst.bin"), { listStart, listSize });
        AddFiles(this->file->ReadBlock(listStart, listSize));
        return std::move(this->reader);
    }

private:
    [[nodiscard]] quint64 ReadPlace(NByteParser& parser) const
    {
        const quint64 place = parser.ReadBe32();
        return place << this->offsetShift;
    }

    void AddStored(const QString& path, const NExtent& data)
    {
        NGamePack::AddStored(*this->reader, this->file, path, data);
    }

    // The program that loads the game
    void AddLoader(quint64 start)
    {
        constexpr quint64 HEADER_SIZE = 0x20;
        constexpr quint64 SIZES_START = 0x14;
        NByteParser header(this->file->ReadBlock(start, HEADER_SIZE));
        header.Skip(SIZES_START);
        const quint64 size = header.ReadBe32();
        const quint64 trailerSize = header.ReadBe32();
        AddStored(QStringLiteral("sys/apploader.img"), { start, HEADER_SIZE + size + trailerSize });
    }

    // Its size is where its last section ends.
    void AddProgram(quint64 start)
    {
        constexpr size_t SECTION_COUNT = 18;
        constexpr quint64 HEADER_SIZE = 0x100;
        constexpr quint64 SIZES_START = 0x90;
        NByteParser offsets(this->file->ReadBlock(start, HEADER_SIZE));
        NByteParser sizes(this->file->ReadBlock(start + SIZES_START, HEADER_SIZE - SIZES_START));
        quint64 end = HEADER_SIZE;
        for(size_t index = 0; index < SECTION_COUNT; index++)
        {
            const quint64 offset = offsets.ReadBe32();
            end = std::max(end, offset + sizes.ReadBe32());
        }
        AddStored(QStringLiteral("sys/main.dol"), { start, end });
    }

    void AddFiles(const QByteArray& list)
    {
        constexpr quint64 ITEM_SIZE = 12;
        constexpr quint32 NAME_MASK = 0xFFFFFF;
        struct NFolder
        {
            quint32 end; // the first item behind the folder
            QString path;
        };
        NByteParser items(list);
        NByteParser names(list);
        items.Skip(8);
        const quint32 count = items.ReadBe32();
        NGamePack::CheckCount(count, ITEM_SIZE, static_cast<quint64>(list.size()));
        std::vector<NFolder> folders{ { count, QStringLiteral("files/") } };
        for(quint32 index = 1; index < count; index++)
        {
            while(folders.size() > 1 && index >= folders.back().end)
            {
                folders.pop_back();
            }
            const quint32 nameField = items.ReadBe32();
            const quint32 offset = items.ReadBe32();
            const quint32 size = items.ReadBe32();
            names.Seek(count * ITEM_SIZE + (nameField & NAME_MASK));
            const QString path = folders.back().path + NProgramFile::CleanName(NGamePack::CleanPath(names.ReadCString()));
            if(nameField & ~NAME_MASK)
            {
                NArchiveEntry entry;
                entry.path = path;
                entry.isDirectory = true;
                this->reader->AddEntry(std::move(entry));
                folders.push_back({ std::min(size, folders.back().end), path + QLatin1Char('/') });
                continue;
            }
            AddStored(path, { quint64{ offset } << this->offsetShift, size });
        }
    }

    NFileReaderPtr file;
    unsigned offsetShift;
    std::unique_ptr<NPackedReader> reader = std::make_unique<NPackedReader>();
};

[[nodiscard]] NArchiveReaderPtr OpenWii(const NDolphinImage::NDisc& disc)
{
    constexpr unsigned OFFSET_SHIFT = 2;
    auto result = std::make_unique<NNestedReader>();
    for(const NWiiDisc::NPartition& partition : NWiiDisc::ReadPartitions(disc))
    {
        result->Add(NGameCubeParser(partition.data, OFFSET_SHIFT).Parse(), [prefix = partition.name + QLatin1Char('/')](const QString& path)
                    {
                        const QString newPath = prefix + path;
                        return newPath;
                    });
    }
    return result;
}

}

QStringList NGameCubeFormat::GetSuffixes() const
{
    return { QStringLiteral("gcm"), QStringLiteral("rvz"), QStringLiteral("wia"), QStringLiteral("gcz"), QStringLiteral("ciso"), QStringLiteral("wbfs") };
}

bool NGameCubeFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = IsGameCube(file) || IsWii(file) || NDolphinImage::IsMatch(file);
    return isMatch;
}

NArchiveReaderPtr NGameCubeFormat::Open(const NFileReaderPtr& file) const
{
    const NDolphinImage::NDisc disc = NDolphinImage::IsMatch(*file) ? NDolphinImage::Open(file) : NDolphinImage::NDisc{ file, {} };
    NArchiveReaderPtr reader;
    if(IsGameCube(*disc.data))
    {
        reader = NGameCubeParser(disc.data, 0).Parse();
    }
    else if(IsWii(*disc.data))
    {
        reader = OpenWii(disc);
    }
    else
    {
        reader = NDiskVolumes::OpenDisk(disc.data, std::nullopt);
    }
    return reader;
}

}
