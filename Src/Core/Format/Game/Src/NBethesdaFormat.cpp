#include "NBethesdaFormat.h"

#include "NBlockSource.h"
#include "NDdsHeader.h"
#include "NFileSource.h"
#include "NGamePack.h"
#include "NJoinedSource.h"
#include "NLz4Decoder.h"
#include "NMemorySource.h"
#include "NXmemDecoder.h"

namespace NoAdZip
{

namespace
{

enum class NMethod
{
    STORED,
    ZLIB,
    XMEM, // LZX, on the Xbox
    LZ4_FRAME,
    LZ4_BLOCK
};

[[nodiscard]] NSourcePtr OpenData(const NFileReaderPtr& file, const NExtent& data, NMethod method, quint64 size)
{
    NSourcePtr source = std::make_unique<NFileSource>(file, data.offset, data.size);
    switch(method)
    {
    case NMethod::STORED:
        break;
    case NMethod::ZLIB:
        source = NGamePack::OpenZlib(std::move(source));
        break;
    case NMethod::XMEM:
        source = std::make_unique<NXmemDecoder>(std::move(source), size);
        break;
    case NMethod::LZ4_FRAME:
        source = std::make_unique<NLz4Decoder>(MakeInput(std::move(source)));
        break;
    case NMethod::LZ4_BLOCK:
    {
        const QByteArray packed = file->ReadBlock(data.offset, data.size);
        const std::vector<quint8> bytes = NLz4Decoder::UnpackBlock({ reinterpret_cast<const quint8*>(packed.constData()), static_cast<size_t>(packed.size()) }, static_cast<size_t>(size));
        source = std::make_unique<NMemorySource>(QByteArray(reinterpret_cast<const char*>(bytes.data()), static_cast<qsizetype>(bytes.size())));
        break;
    }
    }
    return source;
}

void CheckExtent(const NFileReader& file, const NExtent& data)
{
    if(data.offset > file.GetSize() || data.size > file.GetSize() - data.offset)
    {
        ThrowDamaged();
    }
}

[[nodiscard]] NArchiveReaderPtr OpenMorrowind(const NFileReaderPtr& file)
{
    constexpr quint64 HEADER_SIZE = 12;
    constexpr quint64 HASH_SIZE = 8;
    constexpr quint64 ITEM_SIZE = 12;
    NByteParser header(file->ReadBlock(4, HEADER_SIZE - 4));
    const quint64 listSize = header.ReadLe32();
    const quint64 count = header.ReadLe32();
    NGamePack::CheckCount(count, ITEM_SIZE, listSize);
    const QByteArray list = file->ReadBlock(HEADER_SIZE, listSize);
    NByteParser items(list);
    NByteParser nameOffsets(list);
    nameOffsets.Seek(count * 8);
    NByteParser names(list);
    const quint64 dataStart = HEADER_SIZE + listSize + count * HASH_SIZE;
    auto reader = std::make_unique<NPackedReader>();
    for(quint64 index = 0; index < count; index++)
    {
        const quint64 size = items.ReadLe32();
        const quint64 offset = items.ReadLe32();
        names.Seek(count * ITEM_SIZE + nameOffsets.ReadLe32());
        NGamePack::AddStored(*reader, file, NGamePack::CleanPath(names.ReadCString()), { dataStart + offset, size });
    }
    return reader;
}

// The packs of Oblivion, Fallout 3, and Skyrim
class NBsaParser final
{
public:
    explicit NBsaParser(NFileReaderPtr file)
        : file(std::move(file))
    {
    }

    [[nodiscard]] NArchiveReaderPtr Parse()
    {
        constexpr quint64 HEADER_SIZE = 36;
        constexpr quint32 HAS_FOLDER_NAMES = 0x1;
        constexpr quint32 HAS_FILE_NAMES = 0x2;
        constexpr quint32 IS_PACKED = 0x4;
        constexpr quint32 IS_XBOX_PACKED = 0x200;
        constexpr quint32 HAS_NAMES_IN_DATA = 0x100;
        constexpr quint64 FILE_ITEM_SIZE = 16;
        NByteParser header(this->file->ReadBlock(0, HEADER_SIZE));
        header.Skip(4);
        const quint32 version = header.ReadLe32();
        const quint64 listStart = header.ReadLe32();
        const quint32 flags = header.ReadLe32();
        const quint64 folderCount = header.ReadLe32();
        const quint64 fileCount = header.ReadLe32();
        const quint64 folderNameSize = header.ReadLe32();
        const quint64 fileNameSize = header.ReadLe32();
        if(version < FIRST_VERSION || version > NEWEST_VERSION)
        {
            ThrowUnsupported(QStringLiteral("BSA %1").arg(version));
        }
        this->isPacked = (flags & IS_PACKED) != 0;
        this->hasNamesInData = version > FIRST_VERSION && (flags & HAS_NAMES_IN_DATA) != 0;
        this->method = version == NEWEST_VERSION ? NMethod::LZ4_FRAME : NMethod::ZLIB;
        if(version != FIRST_VERSION && version != NEWEST_VERSION && (flags & IS_XBOX_PACKED))
        {
            this->method = NMethod::XMEM;
        }
        const bool hasFolderNames = (flags & HAS_FOLDER_NAMES) != 0;
        const quint64 folderItemSize = version == NEWEST_VERSION ? 24 : 16;
        NGamePack::CheckCount(folderCount, folderItemSize, this->file->GetSize());
        NGamePack::CheckCount(fileCount, FILE_ITEM_SIZE, this->file->GetSize());

        // Each folder name has one more byte for its size.
        const quint64 folderListSize = folderCount * folderItemSize;
        const quint64 fileListSize = fileCount * FILE_ITEM_SIZE + (hasFolderNames ? folderNameSize + folderCount : 0);
        const quint64 namesStart = listStart + folderListSize + fileListSize;
        NByteParser folders(this->file->ReadBlock(listStart, folderListSize));
        NByteParser files(this->file->ReadBlock(listStart + folderListSize, fileListSize));
        NByteParser names((flags & HAS_FILE_NAMES) ? this->file->ReadBlock(namesStart, fileNameSize) : QByteArray());
        for(quint64 folder = 0; folder < folderCount; folder++)
        {
            folders.Skip(8);
            const quint32 count = folders.ReadLe32();
            folders.Skip(folderItemSize - 12);
            QByteArray path;
            if(hasFolderNames)
            {
                const quint8 size = files.ReadU8();
                path = NGamePack::ReadName(files, size) + '/';
            }
            for(quint32 index = 0; index < count; index++)
            {
                const quint64 hash = files.ReadLe64();
                const quint32 size = files.ReadLe32();
                const quint32 offset = files.ReadLe32();
                const QByteArray name = names.GetLeft() > 0 ? names.ReadCString() : QByteArray::number(hash, 16) + ".bin";
                AddItem(path + name, offset, size);
            }
        }
        return std::move(this->reader);
    }

private:
    static constexpr quint32 FIRST_VERSION = 103;
    static constexpr quint32 NEWEST_VERSION = 105;

    void AddItem(const QByteArray& name, quint64 offset, quint32 sizeField)
    {
        constexpr quint32 IS_DIFFERENT = 0x40000000; // packed if the others are not, and the other way round
        constexpr quint32 SIZE_MASK = 0x3FFFFFFF;
        const bool isFilePacked = this->isPacked != ((sizeField & IS_DIFFERENT) != 0);
        NExtent data{ offset, sizeField & SIZE_MASK };
        CheckExtent(*this->file, data);
        QByteArray path = name;
        const auto skip = [&data](quint64 size)
        {
            if(size > data.size)
            {
                ThrowDamaged();
            }
            data.offset += size;
            data.size -= size;
        };
        if(this->hasNamesInData && data.size > 0)
        {
            const quint8 nameSize = NByteParser(this->file->ReadBlock(data.offset, 1)).ReadU8();
            skip(1);
            path = nameSize > 0 && nameSize <= data.size ? this->file->ReadBlock(data.offset, nameSize) : name;
            skip(nameSize);
        }
        quint64 size = data.size;
        if(isFilePacked)
        {
            size = NByteParser(this->file->ReadBlock(data.offset, sizeof(quint32))).ReadLe32();
            skip(sizeof(quint32));
        }
        NArchiveEntry entry;
        entry.path = NGamePack::CleanPath(path);
        entry.size = static_cast<qint64>(size);
        const NMethod fileMethod = isFilePacked ? this->method : NMethod::STORED;
        this->reader->AddFile(std::move(entry), size, std::nullopt, [source = this->file, data, fileMethod, size]
                              {
                                  NSourcePtr result = OpenData(source, data, fileMethod, size);
                                  return result;
                              });
    }

    NFileReaderPtr file;
    bool isPacked = false;
    bool hasNamesInData = false;
    NMethod method = NMethod::ZLIB;
    std::unique_ptr<NPackedReader> reader = std::make_unique<NPackedReader>();
};

// The packs of Fallout 4, Fallout 76, and Starfield
class NBa2Parser final
{
public:
    explicit NBa2Parser(NFileReaderPtr file)
        : file(std::move(file))
    {
    }

    [[nodiscard]] NArchiveReaderPtr Parse()
    {
        constexpr quint64 HEADER_SIZE = 24;
        constexpr quint64 LONG_HEADER_SIZE = 32;
        constexpr quint32 LZ4_METHOD = 3;
        constexpr quint64 MIN_ITEM_SIZE = 24;
        constexpr quint64 MAX_LIST_SIZE = 512ULL * 1024 * 1024;
        NByteParser header(this->file->ReadBlock(4, HEADER_SIZE - 4));
        const quint32 version = header.ReadLe32();
        const QByteArray kind = header.ReadBytes(4);
        const quint32 count = header.ReadLe32();
        const quint64 namesStart = header.ReadLe64();
        quint64 listStart = HEADER_SIZE;
        if(version == 2 || version == 3)
        {
            listStart = LONG_HEADER_SIZE;
        }
        if(version == 3)
        {
            const quint32 method = NByteParser(this->file->ReadBlock(listStart, sizeof(quint32))).ReadLe32();
            this->method = method == LZ4_METHOD ? NMethod::LZ4_BLOCK : NMethod::ZLIB;
            listStart += sizeof(quint32);
        }
        if((kind != "GNRL" && kind != "DX10") || version == 0 || version > NEWEST_VERSION)
        {
            ThrowUnsupported(QStringLiteral("BA2 ") + QString::fromLatin1(kind));
        }
        NGamePack::CheckCount(count, MIN_ITEM_SIZE, this->file->GetSize());
        if(namesStart > this->file->GetSize())
        {
            ThrowDamaged();
        }
        // The list is before the data, and only the names tell nothing about its size, so read it in small blocks.
        NByteParser names(namesStart > 0 ? this->file->ReadBlock(namesStart, std::min(this->file->GetSize() - namesStart, MAX_LIST_SIZE)) : QByteArray());
        this->position = listStart;
        for(quint32 index = 0; index < count; index++)
        {
            NItem item = kind == "GNRL" ? ReadFile() : ReadTexture();
            const QByteArray name = names.GetLeft() > 0 ? ReadLongName(names) : QByteArray::number(index) + '.' + item.suffix;
            AddItem(NGamePack::CleanPath(name), std::move(item));
        }
        return std::move(this->reader);
    }

private:
    static constexpr quint32 NEWEST_VERSION = 8;
    struct NPiece
    {
        NExtent data;
        quint64 size = 0;
        bool isPacked = false;
    };
    struct NItem
    {
        QByteArray suffix;
        QByteArray start; // the header that a texture needs
        std::vector<NPiece> pieces;
    };

    [[nodiscard]] static QByteArray ReadLongName(NByteParser& names)
    {
        const quint16 size = names.ReadLe16();
        const QByteArray name = names.ReadBytes(size);
        return name;
    }

    [[nodiscard]] NByteParser ReadNext(quint64 size)
    {
        NByteParser parser(this->file->ReadBlock(this->position, size));
        this->position += size;
        return parser;
    }

    [[nodiscard]] NPiece ReadPiece(NByteParser& bytes) const
    {
        NPiece piece;
        piece.data.offset = bytes.ReadLe64();
        const quint64 packedSize = bytes.ReadLe32();
        piece.size = bytes.ReadLe32();
        piece.isPacked = packedSize > 0;
        piece.data.size = piece.isPacked ? packedSize : piece.size;
        CheckExtent(*this->file, piece.data);
        return piece;
    }

    [[nodiscard]] NItem ReadFile()
    {
        constexpr quint64 ITEM_SIZE = 36;
        NByteParser bytes = ReadNext(ITEM_SIZE);
        NItem item;
        bytes.Skip(4);
        item.suffix = NGamePack::ReadName(bytes, 4);
        bytes.Skip(8);
        item.pieces.push_back(ReadPiece(bytes));
        return item;
    }

    [[nodiscard]] NItem ReadTexture()
    {
        constexpr quint64 ITEM_SIZE = 24;
        constexpr quint64 PIECE_SIZE = 24;
        NByteParser bytes = ReadNext(ITEM_SIZE);
        NItem item;
        bytes.Skip(4);
        item.suffix = NGamePack::ReadName(bytes, 4);
        bytes.Skip(5);
        const quint8 count = bytes.ReadU8();
        bytes.Skip(2);
        NDdsHeader::NTexture texture;
        texture.height = bytes.ReadLe16();
        texture.width = bytes.ReadLe16();
        texture.mipCount = bytes.ReadU8();
        texture.format = bytes.ReadU8();
        texture.isCube = (bytes.ReadU8() & 1) != 0;
        item.start = NDdsHeader::Make(texture);
        for(quint8 index = 0; index < count; index++)
        {
            NByteParser piece = ReadNext(PIECE_SIZE);
            item.pieces.push_back(ReadPiece(piece));
        }
        return item;
    }

    void AddItem(const QString& path, NItem item)
    {
        quint64 size = static_cast<quint64>(item.start.size());
        for(const NPiece& piece : item.pieces)
        {
            size += piece.size;
        }
        NArchiveEntry entry;
        entry.path = path;
        entry.size = static_cast<qint64>(size);
        this->reader->AddFile(std::move(entry), size, std::nullopt, [source = this->file, item = std::move(item), packing = this->method]
                              {
                                  std::vector<NStreamPart> parts;
                                  parts.push_back({ [start = item.start]
                                                    {
                                                        NSourcePtr part = std::make_unique<NMemorySource>(start);
                                                        return part;
                                                    },
                                                    static_cast<quint64>(item.start.size()), std::nullopt });
                                  for(const NPiece& piece : item.pieces)
                                  {
                                      parts.push_back({ [source, piece, packing]
                                                        {
                                                            NSourcePtr part = OpenData(source, piece.data, piece.isPacked ? packing : NMethod::STORED, piece.size);
                                                            return part;
                                                        },
                                                        piece.size, std::nullopt });
                                  }
                                  NSourcePtr result = std::make_unique<NJoinedSource>(std::move(parts));
                                  return result;
                              });
    }

    NFileReaderPtr file;
    quint64 position = 0;
    NMethod method = NMethod::ZLIB;
    std::unique_ptr<NPackedReader> reader = std::make_unique<NPackedReader>();
};

const QByteArray MORROWIND_MAGIC = QByteArrayLiteral("\x00\x01\x00\x00");

[[nodiscard]] bool IsMorrowind(const NFileReader& file)
{
    // The magic number is only a version, so check that the first name is where the list says.
    constexpr quint64 HEADER_SIZE = 12;
    constexpr quint64 ITEM_SIZE = 12;
    constexpr quint64 HASH_SIZE = 8;
    const QByteArray head = file.Peek(0, HEADER_SIZE);
    if(head.size() < static_cast<qsizetype>(HEADER_SIZE) || !head.startsWith(MORROWIND_MAGIC))
    {
        return false;
    }
    NByteParser header(head);
    header.Skip(4);
    const quint64 listSize = header.ReadLe32();
    const quint64 count = header.ReadLe32();
    const bool hasRoom = count > 0 && count <= NGamePack::MAX_FILES && count * ITEM_SIZE < listSize && HEADER_SIZE + listSize + count * HASH_SIZE <= file.GetSize();
    const bool isMatch = hasRoom && file.Peek(HEADER_SIZE + count * 8, 4) == QByteArray(4, '\0');
    return isMatch;
}

}

QStringList NBethesdaFormat::GetSuffixes() const
{
    return { QStringLiteral("bsa"), QStringLiteral("ba2") };
}

bool NBethesdaFormat::IsMatch(const NFileReader& file) const
{
    const QByteArray magic = file.Peek(0, 4);
    const bool isMatch = magic == QByteArrayLiteral("BSA\0") || magic == "BTDX" || IsMorrowind(file);
    return isMatch;
}

NArchiveReaderPtr NBethesdaFormat::Open(const NFileReaderPtr& file) const
{
    const QByteArray magic = file->Peek(0, 4);
    NArchiveReaderPtr reader;
    if(magic == MORROWIND_MAGIC)
    {
        reader = OpenMorrowind(file);
    }
    else if(magic == "BTDX")
    {
        reader = NBa2Parser(file).Parse();
    }
    else
    {
        reader = NBsaParser(file).Parse();
    }
    return reader;
}

}
