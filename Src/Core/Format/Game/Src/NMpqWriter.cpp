#include "NMpqWriter.h"

#include "NByteBuilder.h"
#include "NChunkPacker.h"
#include "NPackField.h"
#include "NStormCipher.h"
#include "NZlibEncoder.h"

namespace NoAdZip
{

namespace
{

constexpr QLatin1StringView TITLE{ "title" };
constexpr QLatin1StringView PLAYERS{ "players" };
constexpr quint32 HEADER_SIZE = 32;
constexpr size_t SECTOR_SIZE = 4096;
constexpr quint16 SECTOR_SHIFT = 3; // 512 bytes, moved by this
constexpr QLatin1StringView LIST_NAME{ "(listfile)" };

struct NMpqFile
{
    NPackItem item;
    QByteArray name;
    quint64 start = 0;
    quint64 packedSize = 0;
    std::vector<quint32> places; // of the sectors, from the start
};

[[nodiscard]] bool IsWarcraftMap(const QString& suffix)
{
    return suffix == QLatin1StringView("w3x") || suffix == QLatin1StringView("w3m");
}

// Warcraft shows this before it opens a map.
[[nodiscard]] std::vector<quint8> MakeMapHeader(const NPackJob& job)
{
    constexpr size_t MAP_HEADER_SIZE = 512;
    constexpr qsizetype MAX_TITLE_SIZE = 256;
    constexpr quint32 MAX_PLAYERS = 24;
    bool isNumber = false;
    const quint32 players = job.values.value(PLAYERS).trimmed().toUInt(&isNumber);
    if(!isNumber || players == 0 || players > MAX_PLAYERS)
    {
        throw NArchiveError(NArchiveErrorKind::EMPTY_SLOT, PLAYERS);
    }
    NByteBuilder header;
    header.AddBytes(QByteArrayLiteral("HM3W"));
    header.AddLe(quint32{ 0 });
    header.AddBytes(job.values.value(TITLE).toUtf8().first(std::min(job.values.value(TITLE).toUtf8().size(), MAX_TITLE_SIZE)));
    header.AddU8(0);
    header.AddLe(quint32{ 0 }); // flags
    header.AddLe(players);
    header.Pad(MAP_HEADER_SIZE);
    return header.GetBytes();
}

class NMpqBuilder final
{
public:
    NMpqBuilder(const NPackJob& job, const NPackInput& input, NFileWriter& out)
        : job(job)
        , input(input)
        , out(out)
        , start(out.GetPos())
    {
    }

    void Write()
    {
        AddFiles();
        this->out.Write(std::vector<quint8>(HEADER_SIZE));
        for(NMpqFile& file : this->files)
        {
            AddData(file);
        }
        this->pool.Finish();
        const quint64 hashStart = this->out.GetPos();
        const std::vector<quint8> hashes = MakeHashTable();
        this->out.Write(hashes);
        const quint64 blockStart = this->out.GetPos();
        this->out.Write(MakeBlockTable());

        NByteBuilder header;
        header.AddBytes(QByteArrayLiteral("MPQ\x1A"));
        header.AddLe(HEADER_SIZE);
        header.AddLe(NPackField::Fit<quint32>(this->out.GetPos() - this->start));
        header.AddLe(quint16{ 0 }); // the first version
        header.AddLe(SECTOR_SHIFT);
        header.AddLe(NPackField::Fit<quint32>(hashStart - this->start));
        header.AddLe(NPackField::Fit<quint32>(blockStart - this->start));
        header.AddLe(static_cast<quint32>(hashes.size() / ITEM_SIZE));
        header.AddLe(static_cast<quint32>(this->files.size()));
        this->out.WriteAt(this->start, header.GetBytes());
    }

private:
    static constexpr quint64 ITEM_SIZE = 16; // of both tables

    // The names are only in the pack because of a list, which is a file itself.
    void AddFiles()
    {
        QByteArray names;
        for(const NPackItem& item : this->job.GetFiles())
        {
            const bool isMade = item.path == LIST_NAME || item.path == QLatin1StringView("(attributes)") || item.path == QLatin1StringView("(signature)");
            if(!isMade)
            {
                const QByteArray name = NPackField::GetPath(item, '\\');
                this->files.push_back({ item, name, 0, 0, {} });
                names += name + "\r\n";
            }
        }
        const NPackItem list = NPackItem::Make(LIST_NAME, names);
        this->files.push_back({ list, list.path.toLatin1(), 0, 0, {} });
    }

    // Each sector is packed on its own. The list of their places comes before them.
    void AddData(NMpqFile& file)
    {
        const size_t sectorCount = static_cast<size_t>((file.item.size + SECTOR_SIZE - 1) / SECTOR_SIZE);
        const quint64 listSize = sectorCount > 0 ? (sectorCount + 1) * sizeof(quint32) : 0;
        this->pool.AddStep([this, &file, listSize]
                           {
                               file.start = this->out.GetPos();
                               this->out.Write(std::vector<quint8>(static_cast<size_t>(listSize)));
                           });
        const auto pack = [level = this->job.level](std::span<const quint8> sector)
        {
            constexpr quint8 ZLIB = 2;
            std::vector<quint8> packed = NZlibEncoder::Pack(sector, level);
            packed.insert(packed.begin(), ZLIB);
            return packed;
        };
        const auto use = [this, &file](std::span<const quint8> sector, std::vector<quint8>& packed)
        {
            file.places.push_back(NPackField::Fit<quint32>(this->out.GetPos() - file.start));
            this->out.Write(packed.empty() ? sector : std::span<const quint8>(packed));
        };
        const NSourcePtr source = this->input.Open(file.item);
        NChunkPacker::Add(*source, SECTOR_SIZE, &this->input.GetMonitor(), pack, use, this->pool);
        this->pool.AddStep([this, &file]
                           {
                               file.packedSize = this->out.GetPos() - file.start;
                               file.places.push_back(NPackField::Fit<quint32>(file.packedSize));
                               if(file.item.size > 0)
                               {
                                   NByteBuilder list;
                                   for(const quint32 place : file.places)
                                   {
                                       list.AddLe(place);
                                   }
                                   this->out.WriteAt(file.start, list.GetBytes());
                               }
                           });
    }

    [[nodiscard]] std::vector<quint8> MakeHashTable() const
    {
        constexpr size_t MIN_SIZE = 16;
        constexpr quint32 EMPTY = 0xFFFFFFFF;
        const size_t size = std::bit_ceil(std::max(MIN_SIZE, this->files.size() * 4 / 3));
        std::vector<quint32> table(size, EMPTY); // numbers of files
        for(size_t index = 0; index < this->files.size(); index++)
        {
            size_t place = NStormCipher::Hash(this->files[index].name, NStormCipher::NHashKind::PLACE) & (size - 1);
            while(table[place] != EMPTY)
            {
                place = (place + 1) & (size - 1);
            }
            table[place] = static_cast<quint32>(index);
        }
        NByteBuilder bytes;
        for(const quint32 index : table)
        {
            const bool isEmpty = index == EMPTY;
            const QByteArray name = isEmpty ? QByteArray() : this->files[index].name;
            bytes.AddLe(isEmpty ? EMPTY : NStormCipher::Hash(name, NStormCipher::NHashKind::NAME_A));
            bytes.AddLe(isEmpty ? EMPTY : NStormCipher::Hash(name, NStormCipher::NHashKind::NAME_B));
            bytes.AddLe(isEmpty ? EMPTY : 0); // for any language
            bytes.AddLe(index);
        }
        std::vector<quint8> encrypted = Encrypt(bytes.GetBytes(), QByteArrayLiteral("(hash table)"));
        return encrypted;
    }

    [[nodiscard]] std::vector<quint8> MakeBlockTable() const
    {
        constexpr quint32 EXISTS = 0x80000000;
        constexpr quint32 IS_PACKED = 0x200;
        NByteBuilder bytes;
        for(const NMpqFile& file : this->files)
        {
            bytes.AddLe(NPackField::Fit<quint32>(file.start - this->start));
            bytes.AddLe(NPackField::Fit<quint32>(file.packedSize));
            bytes.AddLe(NPackField::Fit<quint32>(file.item.size));
            bytes.AddLe(EXISTS | (file.item.size > 0 ? IS_PACKED : 0));
        }
        std::vector<quint8> encrypted = Encrypt(bytes.GetBytes(), QByteArrayLiteral("(block table)"));
        return encrypted;
    }

    [[nodiscard]] static std::vector<quint8> Encrypt(std::vector<quint8> data, const QByteArray& keyName)
    {
        NStormCipher::Encrypt(data.data(), data.size(), NStormCipher::Hash(keyName, NStormCipher::NHashKind::KEY));
        return data;
    }

    const NPackJob& job;
    const NPackInput& input;
    NFileWriter& out;
    quint64 start; // of the pack in the file
    std::vector<NMpqFile> files;
    NOrderedPool pool{ std::max(1U, std::thread::hardware_concurrency()) };
};

}

QStringList NMpqWriter::GetSuffixes() const
{
    return { QStringLiteral("mpq"), QStringLiteral("w3x"), QStringLiteral("w3m"), QStringLiteral("scm"), QStringLiteral("scx"), QStringLiteral("sc2map") };
}

QList<NPackSlot> NMpqWriter::GetSlots(const QString& suffix) const
{
    QList<NPackSlot> places{ { NPackSlot::MAIN, NSlotKind::FILES, {}, true, {}, {} } };
    if(IsWarcraftMap(suffix))
    {
        places.push_back({ TITLE, NSlotKind::ONE_TEXT, {}, false, {}, QStringLiteral("Map") });
        places.push_back({ PLAYERS, NSlotKind::ONE_TEXT, {}, true, {}, QStringLiteral("12") });
    }
    return places;
}

bool NMpqWriter::IsFolderRoot([[maybe_unused]] const QString& suffix) const
{
    return true;
}

void NMpqWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    if(IsWarcraftMap(job.suffix))
    {
        out.Write(MakeMapHeader(job));
    }
    NMpqBuilder(job, input, out).Write();
}

}
