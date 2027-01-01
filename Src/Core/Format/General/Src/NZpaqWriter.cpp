#include "NZpaqWriter.h"

#include <QCryptographicHash>
#include <QFileInfo>
#include <QHash>

#include "NArchiveError.h"
#include "NByteBuilder.h"
#include "NOrderedPool.h"
#include "NParallelEncoder.h"
#include "NZpaqCipher.h"
#include "NZpaqEncoder.h"

namespace NoAdZip
{

namespace
{

constexpr size_t BLOCK_SIZE = 16 * 1024 * 1024; // of the data that one thread packs
constexpr size_t INDEX_BLOCK_SIZE = 1024 * 1024;
constexpr size_t MAX_FRAGMENT_SIZE = 520192; // zpaq allows no larger ones

// Finds the ends of the fragments from the last bytes, so equal parts of files get the same ends wherever they are.
class NFragmentCutter final
{
public:
    NFragmentCutter()
    {
        constexpr quint64 FACTOR = 0x9E3779B97F4A7C15;
        constexpr int SHIFT = 29;
        quint64 state = 1;
        for(quint64& number : this->numbers)
        {
            state = (state ^ state >> SHIFT) * FACTOR + 1;
            number = state;
        }
    }

    // Returns the size of the first fragment of the data.
    [[nodiscard]] size_t GetSize(std::span<const quint8> data) const
    {
        constexpr size_t MIN_SIZE = 4096;
        constexpr int SIZE_BITS = 16; // 64 KB on average
        constexpr quint64 MASK = ~quint64{ 0 } << (64 - SIZE_BITS);
        const size_t maxSize = std::min(data.size(), MAX_FRAGMENT_SIZE);
        quint64 hash = 0;
        size_t size = std::min(maxSize, MIN_SIZE);
        while(size < maxSize && ((hash & MASK) != 0 || hash == 0))
        {
            hash = (hash << 1) + this->numbers[data[size]];
            size++;
        }
        return size;
    }

private:
    std::array<quint64, 256> numbers{};
};

// Writes one archive.
class NJournalWriter final
{
public:
    NJournalWriter(const NPackJob& job, const NPackInput& input, NFileWriter& out)
        : job(job)
        , input(input)
        , out(out)
        , encoder(job.level, &input.GetMonitor())
        , pool(GetThreadCount(encoder))
    {
        if(!job.password.isEmpty())
        {
            const QByteArray salt = NZpaqCipher::MakeSalt();
            this->cipher.emplace(job.password, salt);
            this->out.Write(salt);
        }
    }

    void Write()
    {
        const quint64 headerPos = this->out.GetPos();
        WriteBlock(MakeHeader(0));
        const quint64 dataPos = this->out.GetPos();
        ReadFiles();
        FinishBlock();
        this->pool.Finish();

        std::vector<quint8> header = MakeHeader(this->out.GetPos() - dataPos);
        Encrypt(header, headerPos);
        this->out.WriteAt(headerPos, header);
        WriteTables();
        WriteFiles();
    }

private:
    using NBytes = std::vector<quint8>;

    struct NFragment
    {
        QByteArray hash;
        quint32 size = 0;
    };
    // The fragments of one block
    struct NBlock
    {
        quint32 first = 0;
        quint32 count = 0;
        quint32 packedSize = 0;
    };

    [[nodiscard]] static size_t GetThreadCount(const NZpaqEncoder& encoder)
    {
        constexpr quint64 MAX_TOTAL_MEMORY = 4ULL * 1024 * 1024 * 1024;
        const quint64 perThread = encoder.GetMemory() + 2 * BLOCK_SIZE;
        return static_cast<size_t>(std::clamp<quint64>(MAX_TOTAL_MEMORY / perThread, 1, std::max(1U, std::thread::hardware_concurrency())));
    }

    [[nodiscard]] static quint64 ToNumber(const QDateTime& time)
    {
        const quint64 number = time.toUTC().toString(QStringLiteral("yyyyMMddHHmmss")).toULongLong();
        return number;
    }

    // kind: c for the header, d for data, h for the table of a data block, and i for files
    [[nodiscard]] QByteArray MakeName(char kind, size_t number) const
    {
        constexpr int DIGITS = 10;
        return QByteArrayLiteral("jDC") + QByteArray::number(this->date) + kind + QByteArray::number(number).rightJustified(DIGITS, '0');
    }

    [[nodiscard]] static QByteArray MakeComment(size_t size)
    {
        return QByteArray::number(size) + QByteArrayLiteral(" jDC\x01");
    }

    // dataSize: of all packed data blocks. It is not known at first.
    [[nodiscard]] NBytes MakeHeader(quint64 dataSize) const
    {
        NByteBuilder content;
        content.AddLe(dataSize);
        NBytes block = NZpaqEncoder::Store(MakeName('c', 1), MakeComment(content.GetBytes().size()), content.GetBytes());
        return block;
    }

    void Encrypt(NBytes& data, quint64 pos) const
    {
        if(this->cipher)
        {
            this->cipher->Apply(data.data(), data.size(), pos);
        }
    }

    void WriteBlock(NBytes block)
    {
        Encrypt(block, this->out.GetPos());
        this->out.Write(block);
    }

    // Files of the same kind help each other, so they are read one after another.
    void ReadFiles()
    {
        std::vector<std::pair<QString, qsizetype>> order;
        this->fileFragments.resize(static_cast<size_t>(this->job.items.size()));
        for(qsizetype index = 0; index < this->job.items.size(); index++)
        {
            const NPackItem& item = this->job.items[index];
            if(item.IsLink())
            {
                ThrowUnsupported(item.path);
            }
            if(!item.isDirectory)
            {
                order.emplace_back(QFileInfo(item.path).suffix().toLower(), index);
            }
        }
        std::ranges::sort(order);
        for(const auto& [suffix, index] : order)
        {
            ReadFile(this->job.items[index], this->fileFragments[static_cast<size_t>(index)]);
        }
    }

    void ReadFile(const NPackItem& item, std::vector<quint32>& numbers)
    {
        constexpr size_t BUFFER_SIZE = 4 * 1024 * 1024;
        const NSourcePtr source = this->input.Open(item);
        NBytes buffer(BUFFER_SIZE);
        size_t size = 0;
        size_t start = 0;
        bool isAtEnd = false;
        bool isFirst = true;
        while(!isAtEnd || start < size)
        {
            if(!isAtEnd && size - start < MAX_FRAGMENT_SIZE)
            {
                std::memmove(buffer.data(), buffer.data() + start, size - start);
                size -= start;
                start = 0;
                size += source->ReadFully(buffer.data() + size, buffer.size() - size);
                isAtEnd = size < buffer.size();
                continue;
            }
            const std::span<const quint8> rest = std::span(buffer).subspan(start, size - start);
            if(isFirst)
            {
                StartFile(NZpaqEncoder::IsRandom(rest));
                isFirst = false;
            }
            const size_t count = this->cutter.GetSize(rest);
            numbers.push_back(AddFragment(rest.first(count)));
            start += count;
        }
        if(numbers.empty()) // zpaq makes no files without fragments
        {
            numbers.push_back(AddFragment({}));
        }
    }

    // Data that cannot get smaller has its own blocks, because others would only get slower with it.
    void StartFile(bool isRandom)
    {
        if(isRandom != this->isRandom)
        {
            FinishBlock();
            this->isRandom = isRandom;
        }
    }

    // Returns the number of the fragment.
    quint32 AddFragment(std::span<const quint8> data)
    {
        const QByteArray hash = QCryptographicHash::hash(QByteArrayView(data.data(), static_cast<qsizetype>(data.size())), QCryptographicHash::Sha1);
        const auto known = this->knownFragments.constFind(hash);
        if(known != this->knownFragments.cend())
        {
            this->input.GetMonitor().Advance(data.size());
            return *known;
        }
        if(this->data.size() + data.size() > BLOCK_SIZE)
        {
            FinishBlock();
        }
        this->data.insert(this->data.end(), data.begin(), data.end());
        this->fragments.push_back({ hash, static_cast<quint32>(data.size()) });
        const quint32 number = static_cast<quint32>(this->fragments.size());
        this->knownFragments.insert(hash, number);
        return number;
    }

    // Packs the fragments that were collected.
    void FinishBlock()
    {
        const quint32 first = this->blocks.empty() ? 1 : this->blocks.back().first + this->blocks.back().count;
        const quint32 count = static_cast<quint32>(this->fragments.size()) + 1 - first;
        if(count == 0)
        {
            return;
        }
        // The sizes follow the data, so an archive without its tables can still be read.
        NByteBuilder sizes;
        for(const NFragment& fragment : std::span(this->fragments).last(count))
        {
            sizes.AddLe(fragment.size);
        }
        sizes.AddLe(first);
        sizes.AddLe(count);
        this->data.insert(this->data.end(), sizes.GetBytes().begin(), sizes.GetBytes().end());
        const size_t index = this->blocks.size();
        this->blocks.push_back({ first, count, 0 });
        const auto content = std::make_shared<const NBytes>(std::move(this->data));
        this->data = {};
        this->pool.Add([this, content, index, name = MakeName('d', first)]
                       {
                           NBytes packed = this->encoder.Pack(name, MakeComment(content->size()), *content);
                           return [this, index, packed = std::move(packed)]
                           {
                               this->blocks[index].packedSize = static_cast<quint32>(packed.size());
                               WriteBlock(packed);
                           };
                       });
    }

    // Where the fragments are, and their checksums
    void WriteTables()
    {
        for(const NBlock& block : this->blocks)
        {
            NByteBuilder table;
            table.AddLe(block.packedSize);
            for(const NFragment& fragment : std::span(this->fragments).subspan(block.first - 1, block.count))
            {
                table.AddBytes(fragment.hash);
                table.AddLe(fragment.size);
            }
            WriteBlock(NZpaqEncoder::Store(MakeName('h', block.first), MakeComment(table.GetBytes().size()), table.GetBytes()));
        }
    }

    // The names and dates, and which fragments each file has
    void WriteFiles()
    {
        constexpr quint8 IS_UNIX = 'u';
        constexpr quint16 MODE_FOLDER = 0040755;
        constexpr quint16 MODE_FILE = 0100644;
        constexpr quint16 MODE_PROGRAM = 0100755;
        const NZpaqEncoder indexEncoder(this->job.level, nullptr);
        NByteBuilder table;
        size_t number = 1;
        const auto flush = [this, &indexEncoder, &table, &number]
        {
            WriteBlock(indexEncoder.Pack(MakeName('i', number), MakeComment(table.GetBytes().size()), table.GetBytes()));
            table = {};
            number++;
        };
        for(qsizetype index = 0; index < this->job.items.size(); index++)
        {
            const NPackItem& item = this->job.items[index];
            const quint64 time = item.modified.isValid() ? ToNumber(item.modified) : 0;
            const std::vector<quint32>& numbers = this->fileFragments[static_cast<size_t>(index)];
            table.AddLe(time > 0 ? time : this->date);
            table.AddBytes(item.path.toUtf8());
            if(item.isDirectory)
            {
                table.AddU8('/');
            }
            table.AddU8(0);
            table.AddLe(static_cast<quint32>(sizeof(IS_UNIX) + sizeof(MODE_FILE)));
            table.AddU8(IS_UNIX);
            table.AddLe(item.isDirectory ? MODE_FOLDER : item.isExecutable ? MODE_PROGRAM
                                                                           : MODE_FILE);
            table.AddLe(static_cast<quint32>(numbers.size()));
            for(const quint32 fragment : numbers)
            {
                table.AddLe(fragment);
            }
            if(table.GetBytes().size() >= INDEX_BLOCK_SIZE)
            {
                flush();
            }
        }
        if(!table.GetBytes().empty())
        {
            flush();
        }
    }

    const NPackJob& job;
    const NPackInput& input;
    NFileWriter& out;
    const quint64 date = ToNumber(QDateTime::currentDateTimeUtc());
    std::optional<NZpaqCipher> cipher; // empty without a password
    NFragmentCutter cutter;
    std::vector<std::vector<quint32>> fileFragments; // for each item
    std::vector<NFragment> fragments;                // their numbers start at 1
    QHash<QByteArray, quint32> knownFragments;       // by their checksums
    std::vector<NBlock> blocks;
    NBytes data;           // of the next block
    bool isRandom = false; // what is in it
    NZpaqEncoder encoder;
    NOrderedPool pool; // the last member, because its work uses the others
};

}

QStringList NZpaqWriter::GetSuffixes() const
{
    return { QStringLiteral("zpaq") };
}

bool NZpaqWriter::CanEncrypt() const
{
    return true;
}

void NZpaqWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    NJournalWriter(job, input, out).Write();
}

}
