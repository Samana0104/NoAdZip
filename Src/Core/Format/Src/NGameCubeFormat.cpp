#include "NGameCubeFormat.h"

#include "NDiskVolumes.h"
#include "NDolphinImage.h"
#include "NGamePack.h"
#include "NNameDecoder.h"
#include "NProgramFile.h"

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
    const bool isWii = file.Peek(WII_MAGIC_START, 4) == QByteArrayLiteral("\x5D\x1C\x9E\xA3");
    return isWii;
}

class NGameCubeParser final
{
public:
    explicit NGameCubeParser(NFileReaderPtr file)
        : file(std::move(file))
    {
    }

    [[nodiscard]] NArchiveReaderPtr Parse()
    {
        constexpr quint64 BOOT_SIZE = 0x440;
        constexpr quint64 SETTINGS_SIZE = 0x2000;
        constexpr quint64 PLACES_START = 0x420;
        NByteParser header(this->file->ReadBlock(0, BOOT_SIZE));
        header.Seek(PLACES_START);
        const quint32 programStart = header.ReadBe32();
        const quint32 listStart = header.ReadBe32();
        const quint32 listSize = header.ReadBe32();
        AddStored(QStringLiteral("sys/boot.bin"), { 0, BOOT_SIZE });
        AddStored(QStringLiteral("sys/bi2.bin"), { BOOT_SIZE, SETTINGS_SIZE });
        AddLoader(BOOT_SIZE + SETTINGS_SIZE);
        AddProgram(programStart);
        AddStored(QStringLiteral("sys/fst.bin"), { listStart, listSize });
        AddFiles(this->file->ReadBlock(listStart, listSize));
        return std::move(this->reader);
    }

private:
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
            AddStored(path, { offset, size });
        }
    }

    NFileReaderPtr file;
    std::unique_ptr<NPackedReader> reader = std::make_unique<NPackedReader>();
};

}

QStringList NGameCubeFormat::GetSuffixes() const
{
    return { QStringLiteral("gcm"), QStringLiteral("rvz"), QStringLiteral("wia"), QStringLiteral("gcz"), QStringLiteral("ciso") };
}

bool NGameCubeFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = IsGameCube(file) || IsWii(file) || NDolphinImage::IsMatch(file);
    return isMatch;
}

NArchiveReaderPtr NGameCubeFormat::Open(const NFileReaderPtr& file) const
{
    const NFileReaderPtr disc = NDolphinImage::IsMatch(*file) ? NDolphinImage::Open(file) : file;
    NArchiveReaderPtr reader;
    if(IsGameCube(*disc))
    {
        reader = NGameCubeParser(disc).Parse();
    }
    else if(IsWii(*disc))
    {
        ThrowUnsupported(QStringLiteral("Wii encryption"));
    }
    else
    {
        reader = NDiskVolumes::OpenDisk(disc, std::nullopt);
    }
    return reader;
}

}
