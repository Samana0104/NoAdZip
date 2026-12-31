#include "NNsisParser.h"

#include <QSet>
#include <QtEndian>

#include "NBranchDecoder.h"
#include "NByteParser.h"
#include "NBzip2Decoder.h"
#include "NFileSource.h"
#include "NInflateDecoder.h"
#include "NLzmaDecoder.h"
#include "NMemorySource.h"
#include "NNameDecoder.h"
#include "NProgramFile.h"
#include "NTimeDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 FIRST_HEADER_SIZE = 28;
constexpr quint64 SIZE_FIELD = sizeof(quint32); // before the header and before each file
constexpr quint32 PACKED_FLAG = 0x80000000;     // in the size
constexpr quint32 MAX_HEADER_SIZE = 64 * 1024 * 1024;
constexpr quint32 MAX_UNINSTALLER_SIZE = 16 * 1024 * 1024; // of each of its parts
constexpr quint32 INSTALL_FOLDER = 21;                     // the number of the variable $INSTDIR

// Reads a part of an uninstaller. Its size is not known.
QByteArray ReadAll(NByteSource& source)
{
    constexpr qsizetype STEP = 64 * 1024;
    QByteArray data;
    size_t count = 0;
    do
    {
        const qsizetype size = data.size();
        data.resize(size + STEP);
        count = source.ReadFully(reinterpret_cast<quint8*>(data.data()) + size, static_cast<size_t>(STEP));
        data.resize(size + static_cast<qsizetype>(count));
        if(data.size() > MAX_UNINSTALLER_SIZE)
        {
            ThrowDamaged();
        }
    } while(count > 0);
    return data;
}

}

NNsisParser::NNsisParser(NFileReaderPtr file)
    : file(std::move(file))
{
}

std::optional<quint64> NNsisParser::FindData(const NFileReader& file)
{
    constexpr quint64 ALIGNMENT = 512;
    const std::optional<quint64> magic = NProgramFile::FindArchive(file, QByteArrayLiteral("\xEF\xBE\xAD\xDENullsoftInst"), [](quint64 offset)
                                                                   {
                                                                       const bool isAligned = offset % ALIGNMENT == sizeof(quint32);
                                                                       return isAligned;
                                                                   });
    std::optional<quint64> start;
    if(magic)
    {
        start = *magic - sizeof(quint32);
    }
    return start;
}

NArchiveReaderPtr NNsisParser::Parse()
{
    const std::optional<quint64> start = FindData(*this->file);
    if(!start)
    {
        ThrowDamaged();
    }
    this->start = *start;
    NByteParser first(this->file->ReadBlock(*start, FIRST_HEADER_SIZE));
    first.Seek(20);
    const quint32 headerSize = first.ReadLe32();
    const quint64 packedStart = *start + FIRST_HEADER_SIZE;
    if(headerSize > MAX_HEADER_SIZE)
    {
        ThrowDamaged();
    }
    DetectMethod(packedStart, headerSize);

    QByteArray header(static_cast<qsizetype>(headerSize), Qt::Uninitialized);
    NArchiveReaderPtr reader;
    if(this->isSolid)
    {
        // Everything is one stream: the header, and then the files with their sizes.
        const quint64 packedSize = this->file->GetSize() - packedStart;
        const NContainer container([file = this->file, method = this->method, packedStart, packedSize]
                                   {
                                       NSourcePtr source = OpenPacked(file, method, packedStart, packedSize);
                                       return source;
                                   });
        const NSourcePtr source = container.Open();
        std::array<quint8, SIZE_FIELD> size{};
        source->ReadExact(size.data(), size.size());
        if(qFromLittleEndian<quint32>(size.data()) != headerSize)
        {
            ThrowDamaged();
        }
        source->ReadExact(reinterpret_cast<quint8*>(header.data()), headerSize);
        ReadScript(header);
        reader = ListSolid(container, *source, SIZE_FIELD + headerSize);
    }
    else
    {
        const quint32 sizeField = NByteParser(this->file->ReadBlock(packedStart, SIZE_FIELD)).ReadLe32();
        const quint64 packedSize = sizeField & ~PACKED_FLAG;
        const NSourcePtr source = OpenPacked(this->file, (sizeField & PACKED_FLAG) != 0 ? this->method : NMethod::STORED, packedStart + SIZE_FIELD, packedSize);
        source->ReadExact(reinterpret_cast<quint8*>(header.data()), headerSize);
        ReadScript(header);
        reader = ListFiles(packedStart + SIZE_FIELD + packedSize);
    }
    return reader;
}

// The program does not say how the data is packed, because only the code for that method is in it.
void NNsisParser::DetectMethod(quint64 start, quint32 headerSize)
{
    constexpr size_t SAMPLE_SIZE = 16;
    constexpr quint8 PACKED_MARK = 0x80;
    const QByteArray sample = this->file->ReadBlock(start, SAMPLE_SIZE);
    const auto findMethod = [&sample](qsizetype pos)
    {
        const auto isLzma = [&sample](qsizetype at)
        {
            // The usual settings, a dictionary that is a multiple of 64 KiB, and the first bytes of the coder
            const bool isMatch = sample.mid(at, 3) == QByteArray("\x5D\0\0", 3) && sample.at(at + 5) == 0 && (sample.at(at + 6) & 0x80) == 0;
            return isMatch;
        };
        NMethod found = NMethod::DEFLATE;
        if(isLzma(pos))
        {
            found = NMethod::LZMA;
        }
        else if(static_cast<quint8>(sample.at(pos)) <= 1 && isLzma(pos + 1))
        {
            found = NMethod::LZMA_X86;
        }
        else if(sample.at(pos) == 0x31 && static_cast<quint8>(sample.at(pos + 1)) < 14)
        {
            found = NMethod::BZIP2; // the start of a block, and the highest byte of a number up to 900000
        }
        return found;
    };
    const quint32 sizeField = qFromLittleEndian<quint32>(sample.constData());
    const NMethod solidMethod = findMethod(0);
    this->isSolid = false;
    if(sizeField == headerSize)
    {
        this->method = NMethod::DEFLATE; // of files, if some are packed anyway
    }
    else if(solidMethod != NMethod::DEFLATE || static_cast<quint8>(sample.at(3)) != PACKED_MARK)
    {
        this->isSolid = true;
        this->method = solidMethod;
    }
    else
    {
        this->method = findMethod(SIZE_FIELD);
    }
}

NSourcePtr NNsisParser::OpenPacked(const NFileReaderPtr& file, NMethod method, quint64 offset, quint64 size)
{
    NSourcePtr source = std::make_unique<NFileSource>(file, offset, size);
    if(method == NMethod::DEFLATE)
    {
        source = std::make_unique<NInflateDecoder>(MakeInput(std::move(source)), NInflateKind::NSIS);
    }
    else if(method == NMethod::BZIP2)
    {
        source = std::make_unique<NBzip2Decoder>(MakeInput(std::move(source)), NBzip2Kind::NSIS);
    }
    else if(method == NMethod::LZMA || method == NMethod::LZMA_X86)
    {
        const NInputPtr input = MakeInput(std::move(source));
        const bool hasFilter = method == NMethod::LZMA_X86 && input->ReadU8() != 0;
        const NLzmaProps props = NLzmaProps::FromByte(input->ReadU8());
        const quint32 dictionarySize = input->ReadLe32();
        source = std::make_unique<NLzmaDecoder>(input, props, dictionarySize, std::nullopt);
        if(hasFilter)
        {
            source = std::make_unique<NBranchDecoder>(std::move(source), NBranchKind::X86);
        }
    }
    return source;
}

void NNsisParser::ReadScript(const QByteArray& header)
{
    constexpr int BLOCK_COUNT = 8;
    constexpr int ENTRY_BLOCK = 2;
    constexpr int TEXT_BLOCK = 3;
    constexpr int LANGUAGE_BLOCK = 4;
    constexpr quint64 ENTRY_SIZE = 7 * sizeof(quint32);
    constexpr quint32 COMMAND_FOLDER = 11;
    constexpr quint32 COMMAND_FILE = 20;
    constexpr quint32 COMMAND_UNINSTALLER = 62;
    struct NBlock
    {
        quint64 offset = 0;
        quint32 count = 0;
    };

    // Programs for 64 bit processors have offsets of 8 bytes.
    const auto readBlocks = [&header](bool isLong, std::array<NBlock, BLOCK_COUNT>& blocks)
    {
        NByteParser parser(header);
        parser.Skip(sizeof(quint32));
        bool isGood = static_cast<quint64>(header.size()) >= sizeof(quint32) + BLOCK_COUNT * (sizeof(quint32) + (isLong ? sizeof(quint64) : sizeof(quint32)));
        for(int index = 0; index < BLOCK_COUNT && isGood; index++)
        {
            blocks[index].offset = isLong ? parser.ReadLe64() : parser.ReadLe32();
            blocks[index].count = parser.ReadLe32();
            isGood = blocks[index].offset <= static_cast<quint64>(header.size());
        }
        return isGood;
    };
    std::array<NBlock, BLOCK_COUNT> blocks{};
    if(!readBlocks(true, blocks) && !readBlocks(false, blocks))
    {
        ThrowDamaged();
    }
    const quint64 textStart = blocks[TEXT_BLOCK].offset;
    const quint64 textEnd = blocks[LANGUAGE_BLOCK].offset;
    if(textEnd <= textStart || blocks[ENTRY_BLOCK].count > static_cast<quint64>(header.size()) / ENTRY_SIZE)
    {
        ThrowDamaged();
    }
    this->texts = header.mid(static_cast<qsizetype>(textStart), static_cast<qsizetype>(textEnd - textStart));
    // The first string is empty.
    this->isUnicode = this->texts.size() >= 2 && this->texts.at(0) == 0 && this->texts.at(1) == 0;

    // Older versions use other codes for variables. The script itself always contains some.
    if(this->isUnicode)
    {
        constexpr char16_t FIRST_CODE = 0xE000;
        constexpr char16_t LAST_CODE = 0xE003;
        for(qsizetype pos = 0; pos + 1 < this->texts.size(); pos += 2)
        {
            const char16_t letter = qFromLittleEndian<char16_t>(this->texts.constData() + pos);
            this->textKind = letter >= FIRST_CODE && letter <= LAST_CODE ? NTextKind::NSIS2_UNICODE : this->textKind;
        }
    }
    else
    {
        constexpr quint8 LAST_NEW_CODE = 4;
        const bool isNew = std::ranges::any_of(this->texts, [](char letter)
                                               {
                                                   const bool isCode = letter > 0 && letter <= LAST_NEW_CODE;
                                                   return isCode;
                                               });
        this->textKind = isNew ? NTextKind::NSIS3 : NTextKind::NSIS2;
    }

    QSet<std::pair<quint64, QString>> known; // scripts can install a file at the same place in several cases
    NByteParser parser(header);
    parser.Seek(blocks[ENTRY_BLOCK].offset);
    for(quint32 index = 0; index < blocks[ENTRY_BLOCK].count; index++)
    {
        const quint32 command = parser.ReadLe32();
        std::array<quint32, 6> values{};
        for(quint32& value : values)
        {
            value = parser.ReadLe32();
        }
        if(command == COMMAND_FOLDER && values[1] != 0)
        {
            this->folder = MakePath(ReadText(values[0]));
        }
        // In other versions, that number is a command that leaves the size of the data at 0.
        else if(command == COMMAND_FILE || (command == COMMAND_UNINSTALLER && values[2] > 0))
        {
            NItem item;
            item.isUninstaller = command == COMMAND_UNINSTALLER;
            item.entry.path = MakePath(ReadText(values[item.isUninstaller ? 0 : 1]));
            item.offset = values[item.isUninstaller ? 1 : 2];
            if(!item.isUninstaller)
            {
                item.entry.modified = NTimeDecoder::FromFileTime(quint64{ values[4] } << 32 | values[3]);
            }
            if(!known.contains({ item.offset, item.entry.path }))
            {
                known.insert({ item.offset, item.entry.path });
                this->items.push_back(std::move(item));
            }
        }
    }
}

QString NNsisParser::ReadText(quint32 position) const
{
    enum class NCode
    {
        NONE,
        QUOTE, // the next letter is no code
        VARIABLE,
        FOLDER,
        LANGUAGE
    };
    constexpr quint8 FIRST_OLD_CODE = 252;
    constexpr quint8 LAST_NEW_CODE = 4;
    constexpr char16_t FIRST_UNICODE_CODE = 0xE000;
    constexpr quint32 LETTER_MASK = 0x7F;
    if((position & 0x80000000) != 0)
    {
        return QStringLiteral("$(LANG_%1)").arg(~position);
    }

    const quint64 letterSize = this->isUnicode ? sizeof(char16_t) : sizeof(char);
    NByteParser parser(this->texts);
    parser.Seek(position * letterSize);
    QString text;
    QByteArray bytes; // letters that were not decoded yet
    const auto finishBytes = [&]
    {
        text += NNameDecoder::Decode(bytes);
        bytes.clear();
    };
    while(parser.GetLeft() >= letterSize)
    {
        const quint32 letter = this->isUnicode ? parser.ReadLe16() : parser.ReadU8();
        if(letter == 0)
        {
            break;
        }
        NCode code = NCode::NONE;
        if(this->textKind == NTextKind::NSIS3 && letter <= LAST_NEW_CODE)
        {
            constexpr std::array<NCode, 4> CODES{ NCode::LANGUAGE, NCode::FOLDER, NCode::VARIABLE, NCode::QUOTE };
            code = CODES[letter - 1];
        }
        else if((this->textKind == NTextKind::NSIS2 && letter >= FIRST_OLD_CODE) || (this->textKind == NTextKind::NSIS2_UNICODE && letter >= FIRST_UNICODE_CODE && letter < FIRST_UNICODE_CODE + 4))
        {
            constexpr std::array<NCode, 4> CODES{ NCode::QUOTE, NCode::VARIABLE, NCode::FOLDER, NCode::LANGUAGE };
            code = CODES[letter & 3];
        }
        if(code == NCode::NONE || code == NCode::QUOTE)
        {
            const quint32 plain = code == NCode::NONE ? letter : (this->isUnicode ? parser.ReadLe16() : parser.ReadU8());
            if(this->isUnicode)
            {
                text += QChar(static_cast<char16_t>(plain));
            }
            else
            {
                bytes += static_cast<char>(plain);
            }
            continue;
        }
        finishBytes();
        // Two bytes with 7 bits each. Old Unicode programs have one number of 15 bits instead.
        const quint32 low = this->isUnicode ? parser.ReadLe16() : parser.ReadU8() | quint32{ parser.ReadU8() } << 8;
        const quint32 number = this->textKind == NTextKind::NSIS2_UNICODE ? low & 0x7FFF : (low & LETTER_MASK) | (low >> 8 & LETTER_MASK) << 7;
        if(code == NCode::VARIABLE)
        {
            text += GetVariable(number);
        }
        else if(code == NCode::FOLDER)
        {
            text += GetFolder(low & 0xFF);
        }
        else
        {
            text += QStringLiteral("$(LANG_%1)").arg(number);
        }
    }
    finishBytes();
    return text;
}

QString NNsisParser::GetVariable(quint32 number)
{
    constexpr quint32 REGISTER_COUNT = 10; // $0 to $9, then $R0 to $R9
    constexpr std::array<const char*, 12> NAMES{ "CMDLINE", "INSTDIR", "OUTDIR", "EXEDIR", "LANGUAGE", "TEMP", "PLUGINSDIR", "EXEPATH", "EXEFILE", "HWNDPARENT", "_CLICK", "_OUTDIR" };
    QString name;
    if(number < REGISTER_COUNT)
    {
        name = QStringLiteral("$%1").arg(number);
    }
    else if(number < 2 * REGISTER_COUNT)
    {
        name = QStringLiteral("$R%1").arg(number - REGISTER_COUNT);
    }
    else if(number < 2 * REGISTER_COUNT + NAMES.size())
    {
        name = QLatin1Char('$') + QLatin1StringView(NAMES[number - 2 * REGISTER_COUNT]);
    }
    else
    {
        name = QStringLiteral("$_%1_").arg(number - 2 * REGISTER_COUNT - NAMES.size()); // the names of other variables are not stored
    }
    return name;
}

// The folders of Windows. The names are those that scripts use.
QString NNsisParser::GetFolder(quint32 number)
{
    struct NFolder
    {
        quint32 number;
        const char* name;
    };
    constexpr std::array<NFolder, 17> FOLDERS{ {
        { 0x00, "$DESKTOP" },
        { 0x02, "$SMPROGRAMS" },
        { 0x05, "$DOCUMENTS" },
        { 0x07, "$SMSTARTUP" },
        { 0x0B, "$STARTMENU" },
        { 0x10, "$DESKTOP" },
        { 0x14, "$FONTS" },
        { 0x16, "$STARTMENU" },
        { 0x17, "$SMPROGRAMS" },
        { 0x18, "$SMSTARTUP" },
        { 0x1A, "$APPDATA" },
        { 0x1C, "$LOCALAPPDATA" },
        { 0x23, "$APPDATA" },
        { 0x24, "$WINDIR" },
        { 0x25, "$SYSDIR" },
        { 0x26, "$PROGRAMFILES" },
        { 0x2B, "$COMMONFILES" },
    } };
    const auto folder = std::ranges::find(FOLDERS, number, &NFolder::number);
    const QString name = folder == FOLDERS.end() ? QStringLiteral("$SHELL_%1").arg(number) : QString::fromLatin1(folder->name);
    return name;
}

// Turns a path of the script into one below the install folder.
QString NNsisParser::MakePath(const QString& name) const
{
    QString path = name;
    path.replace(QLatin1Char('\\'), QLatin1Char('/'));
    const QString installFolder = GetVariable(INSTALL_FOLDER);
    const QString currentFolder = GetVariable(INSTALL_FOLDER + 1);
    if(path.startsWith(currentFolder))
    {
        path = this->folder + path.mid(currentFolder.size());
    }
    else if(!path.startsWith(QLatin1Char('$')) && path.indexOf(QLatin1Char(':')) != 1 && !this->folder.isEmpty())
    {
        path = this->folder + QLatin1Char('/') + path;
    }
    if(path == installFolder || path.startsWith(installFolder + QLatin1Char('/')))
    {
        path = path.mid(installFolder.size() + 1);
    }
    path.remove(QLatin1Char(':'));
    while(path.endsWith(QLatin1Char('/')) || path.startsWith(QLatin1Char('/')))
    {
        path = path.endsWith(QLatin1Char('/')) ? path.chopped(1) : path.mid(1);
    }
    return path;
}

QByteArray NNsisParser::MakeUninstaller(const std::function<QByteArray()>& readBlock) const
{
    if(this->start > MAX_UNINSTALLER_SIZE)
    {
        ThrowDamaged();
    }
    QByteArray program = this->file->ReadBlock(0, this->start);
    // The uninstaller has its own icon: a list of places in the program, each with its new bytes
    NByteParser patches(readBlock());
    while(patches.GetLeft() >= 2 * sizeof(quint32))
    {
        const quint32 size = patches.ReadLe32();
        const quint32 offset = patches.ReadLe32();
        if(size == 0)
        {
            break;
        }
        if(offset > this->start || size > this->start - offset)
        {
            ThrowDamaged();
        }
        program.replace(offset, size, patches.ReadBytes(size));
    }
    program += readBlock();
    return program;
}

void NNsisParser::AddUninstaller(NPackedReader& reader, NArchiveEntry entry, const QByteArray& program)
{
    entry.size = program.size();
    reader.AddFile(std::move(entry), static_cast<quint64>(program.size()), std::nullopt, [program]
                   {
                       NSourcePtr source = std::make_unique<NMemorySource>(program);
                       return source;
                   });
}

NArchiveReaderPtr NNsisParser::ListSolid(const NContainer& container, NByteSource& source, quint64 position)
{
    const quint64 dataStart = position;
    std::ranges::stable_sort(this->items, {}, &NItem::offset);
    auto reader = std::make_unique<NPackedReader>();
    std::optional<quint64> lastOffset;
    qsizetype firstIndex = 0;
    qint64 size = 0;
    std::vector<std::pair<NArchiveEntry, QByteArray>> uninstallers;
    for(NItem& item : this->items)
    {
        const qsizetype index = reader->GetEntries().size();
        if(lastOffset == item.offset)
        {
            // The same file at another place
            item.entry.size = size;
            item.entry.isHardLink = true;
            item.entry.linkTarget = reader->GetEntries().at(firstIndex).path;
            reader->AddEntry(std::move(item.entry));
            continue;
        }
        const quint64 start = dataStart + item.offset;
        if(start < position)
        {
            ThrowDamaged();
        }
        source.Skip(start - position);
        if(item.isUninstaller)
        {
            position = start;
            const QByteArray program = MakeUninstaller([&source, &position]
                                                       {
                                                           std::array<quint8, SIZE_FIELD> sizeField{};
                                                           source.ReadExact(sizeField.data(), sizeField.size());
                                                           const quint32 blockSize = qFromLittleEndian<quint32>(sizeField.data());
                                                           if(blockSize > MAX_UNINSTALLER_SIZE)
                                                           {
                                                               ThrowDamaged();
                                                           }
                                                           QByteArray block(blockSize, Qt::Uninitialized);
                                                           source.ReadExact(reinterpret_cast<quint8*>(block.data()), blockSize);
                                                           position += SIZE_FIELD + blockSize;
                                                           return block;
                                                       });
            uninstallers.emplace_back(std::move(item.entry), program);
            size = 0;
            continue;
        }
        std::array<quint8, SIZE_FIELD> sizeField{};
        source.ReadExact(sizeField.data(), sizeField.size());
        size = qFromLittleEndian<quint32>(sizeField.data());
        position = start + SIZE_FIELD;
        lastOffset = item.offset;
        firstIndex = index;
        item.entry.size = size;
        NPackedFile packed;
        packed.offset = position;
        packed.size = static_cast<quint64>(size);
        container.AddFile(*reader, std::move(item.entry), std::move(packed));
    }
    try
    {
        source.Skip(static_cast<quint64>(size)); // the last file, so that all of the data is kept
        container.Finish(*reader);
    }
    catch(const NArchiveError&)
    {
        // Extracting that file reports it.
    }
    // These have streams of their own, so they come after the files of the common stream.
    for(auto& [entry, program] : uninstallers)
    {
        AddUninstaller(*reader, std::move(entry), program);
    }
    return reader;
}

NArchiveReaderPtr NNsisParser::ListFiles(quint64 dataStart)
{
    auto reader = std::make_unique<NPackedReader>();
    struct NBlock
    {
        quint64 size = 0; // in the file
        bool isPacked = false;
    };
    const auto findBlock = [this](quint64 start)
    {
        const quint32 sizeField = NByteParser(this->file->ReadBlock(start, SIZE_FIELD)).ReadLe32();
        const NBlock block{ sizeField & ~PACKED_FLAG, (sizeField & PACKED_FLAG) != 0 };
        if(block.size > this->file->GetSize() - start - SIZE_FIELD)
        {
            ThrowDamaged();
        }
        return block;
    };
    for(NItem& item : this->items)
    {
        const quint64 start = dataStart + item.offset;
        if(item.isUninstaller)
        {
            const QByteArray program = MakeUninstaller([this, &findBlock, position = start]() mutable
                                                       {
                                                           const NBlock block = findBlock(position);
                                                           const NSourcePtr source = OpenPacked(this->file, block.isPacked ? this->method : NMethod::STORED, position + SIZE_FIELD, block.size);
                                                           position += SIZE_FIELD + block.size;
                                                           const QByteArray data = ReadAll(*source);
                                                           return data;
                                                       });
            AddUninstaller(*reader, std::move(item.entry), program);
            continue;
        }
        const auto [size, isPacked] = findBlock(start);
        item.entry.size = isPacked ? NArchiveEntry::UNKNOWN_SIZE : static_cast<qint64>(size);
        std::optional<quint64> knownSize;
        if(!isPacked)
        {
            knownSize = size;
        }
        reader->AddFile(std::move(item.entry), knownSize, std::nullopt, [file = this->file, method = isPacked ? this->method : NMethod::STORED, start, size]
                        {
                            NSourcePtr source = OpenPacked(file, method, start + SIZE_FIELD, size);
                            return source;
                        });
    }
    return reader;
}

}
