#include "N7zWriter.h"

#include <QFileInfo>
#include <QRandomGenerator>

#include "NByteBuilder.h"
#include "NChainSink.h"
#include "NCrc32.h"
#include "NKeyMaker.h"
#include "NLzma2Encoder.h"
#include "NParallelEncoder.h"
#include "NTimeEncoder.h"
#include "NVectorSink.h"
#include "NX86Encoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint8 ID_END = 0x00;
constexpr quint8 ID_HEADER = 0x01;
constexpr quint8 ID_MAIN_STREAMS = 0x04;
constexpr quint8 ID_FILES = 0x05;
constexpr quint8 ID_PACK_INFO = 0x06;
constexpr quint8 ID_UNPACK_INFO = 0x07;
constexpr quint8 ID_SUB_STREAMS = 0x08;
constexpr quint8 ID_SIZE = 0x09;
constexpr quint8 ID_CRC = 0x0A;
constexpr quint8 ID_FOLDER = 0x0B;
constexpr quint8 ID_CODER_SIZES = 0x0C;
constexpr quint8 ID_FILE_COUNTS = 0x0D;
constexpr quint8 ID_EMPTY_STREAM = 0x0E;
constexpr quint8 ID_EMPTY_FILE = 0x0F;
constexpr quint8 ID_NAMES = 0x11;
constexpr quint8 ID_MODIFIED = 0x14;
constexpr quint8 ID_ATTRIBUTES = 0x15;
constexpr quint8 ID_PACKED_HEADER = 0x17;

constexpr quint64 START_SIZE = 32; // the signature, and where the header is
constexpr quint32 ATTRIBUTE_DIRECTORY = 0x10;
constexpr quint32 ATTRIBUTE_ARCHIVE = 0x20;
constexpr quint32 ATTRIBUTE_UNIX = 0x8000; // the high 16 bits hold the Unix mode
constexpr quint32 MODE_FILE = 0100644;
constexpr quint32 MODE_EXECUTABLE = 0100755;
constexpr quint32 MODE_DIRECTORY = 0040755;
constexpr quint32 MODE_LINK = 0120777;
constexpr unsigned KEY_ROUND_BITS = 19;
constexpr qsizetype START_BLOCK_SIZE = 16;

const QByteArray& GetCodeSuffixes()
{
    static const QByteArray suffixes = QByteArrayLiteral(" exe dll sys ocx scr cpl drv efi so ");
    return suffixes;
}

// The variable length numbers of 7z: the 1 bits at the start say how many bytes follow.
void AddNumber(NByteBuilder& builder, quint64 value)
{
    quint8 first = 0;
    quint8 mask = 0x80;
    int byteCount = 0;
    while(byteCount < 8 && value >= (1ULL << (7 * (byteCount + 1))))
    {
        first |= mask;
        mask >>= 1;
        byteCount++;
    }
    if(byteCount < 8)
    {
        first |= static_cast<quint8>(value >> (8 * byteCount));
    }
    builder.AddU8(first);
    for(int index = 0; index < byteCount; index++)
    {
        builder.AddU8(static_cast<quint8>(value >> (8 * index)));
    }
}

void AddBits(NByteBuilder& builder, const std::vector<bool>& bits)
{
    quint8 byte = 0;
    for(size_t index = 0; index < bits.size(); index++)
    {
        byte |= bits[index] ? static_cast<quint8>(0x80 >> (index % 8)) : 0;
        if(index % 8 == 7 || index + 1 == bits.size())
        {
            builder.AddU8(byte);
            byte = 0;
        }
    }
}

void AddProperty(NByteBuilder& builder, quint8 id, const NByteBuilder& content)
{
    builder.AddU8(id);
    AddNumber(builder, content.GetBytes().size());
    builder.AddBytes(content.GetBytes());
}

// Files that are packed together
struct NFolder
{
    std::vector<size_t> files; // indexes of the sorted items
    bool isCode = false;
    quint64 size = 0;
    quint64 packedSize = 0; // after LZMA2
    quint64 storedSize = 0; // in the archive, with the padding of the encryption
    quint8 dictionaryProperty = 0;
    QByteArray startBlock; // of the encryption
};

// The files of a folder one after another. Calculates the checksum of each file.
class NFolderSource final : public NByteSource
{
public:
    NFolderSource(const NFolder& folder, const std::vector<const NPackItem*>& items, const NPackInput& input, std::vector<quint32>& crcs)
        : folder(folder)
        , items(items)
        , input(input)
        , crcs(crcs)
    {
    }

    [[nodiscard]] size_t Read(quint8* out, size_t size) override
    {
        size_t count = 0;
        while(count == 0 && size > 0)
        {
            if(!this->current)
            {
                if(this->nextFile == this->folder.files.size())
                {
                    break;
                }
                this->current = this->input.Open(*this->items[this->folder.files[this->nextFile]]);
            }
            count = this->current->Read(out, size);
            quint32& crc = this->crcs[this->folder.files[this->nextFile]];
            crc = NCrc32::Update(crc, out, count);
            if(count == 0)
            {
                this->current.reset();
                this->nextFile++;
            }
        }
        return count;
    }

private:
    const NFolder& folder;
    const std::vector<const NPackItem*>& items;
    const NPackInput& input;
    std::vector<quint32>& crcs;
    size_t nextFile = 0;
    NSourcePtr current;
};

class N7zBuilder final
{
public:
    N7zBuilder(const NPackJob& job, const NPackInput& input, NFileWriter& out)
        : job(job)
        , input(input)
        , out(out)
    {
        if(!job.password.isEmpty())
        {
            NKeyMaker maker;
            this->key = maker.Make7z(job.password, {}, KEY_ROUND_BITS);
        }
    }

    void Run()
    {
        SortItems();
        MakeFolders();
        this->crcs.assign(this->items.size(), 0);
        this->out.Write(std::vector<quint8>(START_SIZE)); // filled in at the end

        const NLzma2Encoder encoder(this->job.level);
        {
            NOrderedPool pool(NParallelEncoder::GetThreadCount(encoder));
            for(NFolder& folder : this->folders)
            {
                PackFolder(folder, pool);
            }
            pool.Finish();
        }
        WriteHeader();
    }

private:
    // Files of the same kind come one after another, because they have more in common.
    void SortItems()
    {
        struct NSortItem
        {
            const NPackItem* item;
            bool isCode;
            QString suffix;
            QString name;
        };
        std::vector<NSortItem> filled;
        std::vector<const NPackItem*> empty;
        for(const NPackItem& item : this->job.items)
        {
            if(NPackInput::GetSize(item) == 0)
            {
                empty.push_back(&item);
                continue;
            }
            const QFileInfo info(item.path);
            const QString suffix = info.suffix().toLower();
            const bool isCode = !item.IsLink() && !suffix.isEmpty() && GetCodeSuffixes().contains(' ' + suffix.toUtf8() + ' ');
            filled.push_back({ &item, isCode, suffix, info.fileName().toLower() });
        }
        std::stable_sort(filled.begin(), filled.end(), [](const NSortItem& first, const NSortItem& second)
                         {
                             return std::tie(first.isCode, first.suffix, first.name) < std::tie(second.isCode, second.suffix, second.name);
                         });
        for(const NSortItem& item : filled)
        {
            this->items.push_back(item.item);
            this->isCode.push_back(item.isCode);
        }
        this->filledCount = this->items.size();
        this->items.insert(this->items.end(), empty.begin(), empty.end());
    }

    // Each folder has about one block. Larger ones would not get smaller, but they would be slower to unpack.
    void MakeFolders()
    {
        const NLzmaPacker::NSettings settings = NLzmaPacker::GetSettings(this->job.level);
        for(size_t index = 0; index < this->filledCount; index++)
        {
            const quint64 size = NPackInput::GetSize(*this->items[index]);
            const bool isNew = this->folders.empty() || this->folders.back().isCode != this->isCode[index] || this->folders.back().size + size > settings.blockSize;
            if(isNew)
            {
                NFolder folder;
                folder.isCode = this->isCode[index];
                this->folders.push_back(std::move(folder));
            }
            this->folders.back().files.push_back(index);
            this->folders.back().size += size;
        }
        for(NFolder& folder : this->folders)
        {
            const quint32 dictionarySize = static_cast<quint32>(std::min<quint64>(folder.size, settings.dictionarySize));
            folder.dictionaryProperty = NLzma2Encoder::GetDictionaryProperty(dictionarySize);
            folder.startBlock = MakeStartBlock();
        }
    }

    [[nodiscard]] static QByteArray MakeStartBlock()
    {
        std::array<quint32, START_BLOCK_SIZE / sizeof(quint32)> words;
        QRandomGenerator::system()->fillRange(words.data(), static_cast<qsizetype>(words.size()));
        return { reinterpret_cast<const char*>(words.data()), START_BLOCK_SIZE };
    }

    // Where the packed data of a folder goes
    class NFolderSink final : public NByteSink
    {
    public:
        NFolderSink(NFolder& folder, NFileWriter& out, const QByteArray& key)
            : folder(folder)
            , out(out)
        {
            if(!key.isEmpty())
            {
                this->chain.emplace(out, key, folder.startBlock);
            }
        }

        using NByteSink::Write;
        void Write(const quint8* data, size_t size) override
        {
            this->folder.packedSize += size;
            if(this->chain)
            {
                this->chain->Write(data, size);
            }
            else
            {
                this->out.Write(data, size);
            }
        }

        void Finish()
        {
            if(this->chain)
            {
                this->chain->Finish();
                this->folder.storedSize = (this->folder.packedSize + NBlockCipher::BLOCK_SIZE - 1) / NBlockCipher::BLOCK_SIZE * NBlockCipher::BLOCK_SIZE;
            }
            else
            {
                this->folder.storedSize = this->folder.packedSize;
            }
        }

    private:
        NFolder& folder;
        NFileWriter& out;
        std::optional<NChainSink> chain;
    };

    void PackFolder(NFolder& folder, NOrderedPool& pool)
    {
        struct NChain
        {
            NChain(NFolder& folder, NFileWriter& out, const QByteArray& key, NPackLevel level)
                : sink(folder, out, key)
                , encoder(level)
            {
            }

            NFolderSink sink;
            NLzma2Encoder encoder;
        };
        const auto chain = std::make_shared<NChain>(folder, this->out, this->key, this->job.level);
        chain->encoder.SetMonitor(this->input.GetMonitor());
        const auto openFolder = [this, &folder]
        {
            NSourcePtr source = std::make_unique<NFolderSource>(folder, this->items, this->input, this->crcs);
            if(folder.isCode)
            {
                source = std::make_unique<NX86Encoder>(std::move(source));
            }
            return source;
        };
        if(folder.size <= chain->encoder.GetBlockSize())
        {
            // Opening many small files takes long, so each thread opens its own.
            pool.Add([chain, openFolder, size = static_cast<size_t>(folder.size)]
                     {
                         const auto data = std::make_shared<std::vector<quint8>>(size);
                         openFolder()->ReadExact(data->data(), data->size());
                         // The step holds the data too, because it can still use it.
                         return [chain, data, step = chain->encoder.Encode(*data, 0, true, chain->sink)]
                         {
                             step();
                             chain->encoder.Finish(chain->sink);
                         };
                     });
        }
        else
        {
            const NSourcePtr source = openFolder();
            NParallelEncoder::Add(*source, chain->encoder, chain->sink, pool);
        }
        pool.AddStep([chain]
                     {
                         chain->sink.Finish();
                     });
    }

    // Describes how a folder was packed. The coders are in the order of unpacking, as some programs expect.
    void AddCoders(NByteBuilder& builder, const NFolder& folder) const
    {
        constexpr quint8 HAS_PROPERTIES = 0x20;
        const bool isEncrypted = !this->key.isEmpty();
        const quint64 coderCount = 1 + (folder.isCode ? 1U : 0U) + (isEncrypted ? 1U : 0U);
        AddNumber(builder, coderCount);
        if(isEncrypted)
        {
            constexpr std::array<quint8, 5> AES_CODER{ 4 | HAS_PROPERTIES, 0x06, 0xF1, 0x07, 0x01 };
            constexpr quint8 HAS_START_BLOCK = 0x40;
            builder.AddBytes(AES_CODER);
            AddNumber(builder, 2 + START_BLOCK_SIZE);
            builder.AddU8(KEY_ROUND_BITS | HAS_START_BLOCK);
            builder.AddU8(START_BLOCK_SIZE - 1); // no salt
            builder.AddBytes(folder.startBlock);
        }
        constexpr std::array<quint8, 3> LZMA2_CODER{ 1 | HAS_PROPERTIES, 0x21, 1 };
        builder.AddBytes(LZMA2_CODER);
        builder.AddU8(folder.dictionaryProperty);
        if(folder.isCode)
        {
            constexpr std::array<quint8, 5> X86_CODER{ 4, 0x03, 0x03, 0x01, 0x03 };
            builder.AddBytes(X86_CODER);
        }
        // The input of each coder is the output of the one before.
        for(quint64 index = 1; index < coderCount; index++)
        {
            AddNumber(builder, index);
            AddNumber(builder, index - 1);
        }
    }

    void AddStreams(NByteBuilder& builder, std::span<const NFolder> list, quint64 offset, const quint32* onlyCrc) const
    {
        builder.AddU8(ID_PACK_INFO);
        AddNumber(builder, offset);
        AddNumber(builder, list.size());
        builder.AddU8(ID_SIZE);
        for(const NFolder& folder : list)
        {
            AddNumber(builder, folder.storedSize);
        }
        builder.AddU8(ID_END);

        builder.AddU8(ID_UNPACK_INFO);
        builder.AddU8(ID_FOLDER);
        AddNumber(builder, list.size());
        builder.AddU8(0); // not in another stream
        for(const NFolder& folder : list)
        {
            AddCoders(builder, folder);
        }
        builder.AddU8(ID_CODER_SIZES);
        for(const NFolder& folder : list)
        {
            if(!this->key.isEmpty())
            {
                AddNumber(builder, folder.packedSize);
            }
            AddNumber(builder, folder.size);
            if(folder.isCode)
            {
                AddNumber(builder, folder.size);
            }
        }
        if(onlyCrc)
        {
            builder.AddU8(ID_CRC);
            builder.AddU8(1); // all have one
            builder.AddLe(*onlyCrc);
        }
        builder.AddU8(ID_END);
    }

    [[nodiscard]] std::vector<quint8> MakeHeader() const
    {
        NByteBuilder header;
        header.AddU8(ID_HEADER);
        if(!this->folders.empty())
        {
            header.AddU8(ID_MAIN_STREAMS);
            AddStreams(header, this->folders, 0, nullptr);
            header.AddU8(ID_SUB_STREAMS);
            header.AddU8(ID_FILE_COUNTS);
            for(const NFolder& folder : this->folders)
            {
                AddNumber(header, folder.files.size());
            }
            header.AddU8(ID_SIZE);
            for(const NFolder& folder : this->folders)
            {
                // The last size follows from the size of the folder.
                for(size_t index = 0; index + 1 < folder.files.size(); index++)
                {
                    AddNumber(header, NPackInput::GetSize(*this->items[folder.files[index]]));
                }
            }
            header.AddU8(ID_CRC);
            header.AddU8(1); // all have one
            for(size_t index = 0; index < this->filledCount; index++)
            {
                header.AddLe(this->crcs[index]);
            }
            header.AddU8(ID_END);
            header.AddU8(ID_END);
        }
        AddFiles(header);
        header.AddU8(ID_END);
        return header.GetBytes();
    }

    void AddFiles(NByteBuilder& header) const
    {
        const size_t count = this->items.size();
        header.AddU8(ID_FILES);
        AddNumber(header, count);
        if(this->filledCount < count)
        {
            std::vector<bool> isEmpty(count);
            std::vector<bool> isEmptyFile;
            for(size_t index = this->filledCount; index < count; index++)
            {
                isEmpty[index] = true;
                isEmptyFile.push_back(!this->items[index]->isDirectory);
            }
            NByteBuilder bits;
            AddBits(bits, isEmpty);
            AddProperty(header, ID_EMPTY_STREAM, bits);
            NByteBuilder fileBits;
            AddBits(fileBits, isEmptyFile);
            AddProperty(header, ID_EMPTY_FILE, fileBits);
        }

        NByteBuilder names;
        NByteBuilder times;
        NByteBuilder attributes;
        names.AddU8(0); // not in another stream
        times.AddU8(1); // all have one
        times.AddU8(0);
        attributes.AddU8(1);
        attributes.AddU8(0);
        for(const NPackItem* item : this->items)
        {
            for(const QChar letter : item->path)
            {
                names.AddLe(static_cast<quint16>(letter.unicode()));
            }
            names.AddLe(quint16{ 0 });
            times.AddLe(NTimeEncoder::ToFileTime(item->modified));
            const quint32 mode = item->IsLink() ? MODE_LINK : item->isDirectory ? MODE_DIRECTORY
                                                          : item->isExecutable  ? MODE_EXECUTABLE
                                                                                : MODE_FILE;
            attributes.AddLe((mode << 16) | ATTRIBUTE_UNIX | (item->isDirectory ? ATTRIBUTE_DIRECTORY : ATTRIBUTE_ARCHIVE));
        }
        AddProperty(header, ID_NAMES, names);
        AddProperty(header, ID_MODIFIED, times);
        AddProperty(header, ID_ATTRIBUTES, attributes);
        header.AddU8(ID_END);
    }

    void WriteHeader()
    {
        std::vector<quint8> header;
        if(!this->items.empty())
        {
            header = PackHeader(MakeHeader());
        }
        const quint64 headerPos = this->out.GetPos();
        this->out.Write(header);

        NByteBuilder place;
        place.AddLe(headerPos - START_SIZE);
        place.AddLe(static_cast<quint64>(header.size()));
        place.AddLe(NCrc32::Update(0, header.data(), header.size()));
        constexpr std::array<quint8, 8> SIGNATURE{ '7', 'z', 0xBC, 0xAF, 0x27, 0x1C, 0, 4 }; // and the version
        NByteBuilder start;
        start.AddBytes(SIGNATURE);
        start.AddLe(NCrc32::Update(0, place.GetBytes().data(), place.GetBytes().size()));
        start.AddBytes(place.GetBytes());
        this->out.WriteAt(0, start.GetBytes());
    }

    // Packs the header like a file, and returns a small header that says how to read it.
    [[nodiscard]] std::vector<quint8> PackHeader(const std::vector<quint8>& header)
    {
        const quint64 offset = this->out.GetPos() - START_SIZE;
        NLzmaPacker::NSettings settings = NLzmaPacker::GetSettings(this->job.level);
        settings.dictionarySize = std::min(settings.dictionarySize, static_cast<quint32>(std::bit_ceil(std::max<size_t>(header.size(), 4096))));
        std::vector<quint8> packed = NLzmaPacker(header, settings).PackLzma2();
        packed.push_back(0); // the end mark

        NFolder folder;
        folder.size = header.size();
        folder.dictionaryProperty = NLzma2Encoder::GetDictionaryProperty(settings.dictionarySize);
        folder.startBlock = MakeStartBlock();
        NFolderSink sink(folder, this->out, this->key);
        sink.Write(packed);
        sink.Finish();

        const quint32 crc = NCrc32::Update(0, header.data(), header.size());
        NByteBuilder builder;
        builder.AddU8(ID_PACKED_HEADER);
        AddStreams(builder, std::span(&folder, 1), offset, &crc);
        builder.AddU8(ID_END);
        return builder.GetBytes();
    }

    const NPackJob& job;
    const NPackInput& input;
    NFileWriter& out;
    QByteArray key;
    std::vector<const NPackItem*> items; // the ones with data come first
    std::vector<bool> isCode;
    size_t filledCount = 0; // items with data
    std::vector<quint32> crcs;
    std::vector<NFolder> folders;
};

}

QStringList N7zWriter::GetSuffixes() const
{
    return { QStringLiteral("7z"), QStringLiteral("cb7") };
}

bool N7zWriter::CanPackMany() const
{
    return true;
}

bool N7zWriter::CanEncrypt() const
{
    return true;
}

void N7zWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    N7zBuilder(job, input, out).Run();
}

}
