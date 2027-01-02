#include "NStuffItWriter.h"

#include "NArchiveError.h"
#include "NByteBuilder.h"
#include "NChecksum.h"
#include "NFilePacker.h"
#include "NMacPack.h"
#include "NPackField.h"
#include "NPackTree.h"
#include "NParallelEncoder.h"
#include "NStuffItEncoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint8 METHOD_STORE = 0;
constexpr quint8 METHOD_LZ_HUFFMAN = 13;
constexpr quint8 FOLDER_START = 32;
constexpr quint8 FOLDER_END = 33;
constexpr quint64 ENTRY_SIZE = 112;

struct NPart
{
    quint8 method = METHOD_STORE;
    quint32 size = 0;
    quint32 packedSize = 0;
    quint16 crc = 0;
};

struct NEntry
{
    NMacFile mac;
    std::vector<quint8> packedResource;
    NPart resource;
    NPart data;
    quint64 offset = 0;
};

std::vector<quint8> MakeHeader(const NEntry& entry)
{
    NByteBuilder header;
    header.AddU8(entry.resource.method);
    header.AddU8(entry.data.method);
    header.AddU8(static_cast<quint8>(entry.mac.name.size()));
    header.AddBytes(NPackField::Pad(entry.mac.name, NMacPack::MAX_NAME));
    header.AddBytes(entry.mac.kind);
    header.AddBe(entry.mac.flags);
    header.AddBe(entry.mac.created);
    header.AddBe(entry.mac.modified);
    header.AddBe(entry.resource.size);
    header.AddBe(entry.data.size);
    header.AddBe(entry.resource.packedSize);
    header.AddBe(entry.data.packedSize);
    header.AddBe(entry.resource.crc);
    header.AddBe(entry.data.crc);
    header.AddBytes(QByteArray(static_cast<qsizetype>(ENTRY_SIZE - sizeof(quint16) - header.GetBytes().size()), '\0'));
    const quint16 crc = NCrc16Checksum::Calculate(0, header.GetBytes().data(), header.GetBytes().size());
    header.AddBe(crc);
    const std::vector<quint8> bytes = header.GetBytes();
    return bytes;
}

std::vector<quint8> MakeArchiveHeader(const quint16 count, const quint32 size)
{
    NByteBuilder header;
    header.AddBytes(QByteArrayLiteral("SIT!"));
    header.AddBe(count);
    header.AddBe(size);
    header.AddBytes(QByteArrayLiteral("rLau"));
    header.AddU8(1); // version
    header.AddBytes(QByteArray(7, '\0'));
    const std::vector<quint8> bytes = header.GetBytes();
    return bytes;
}

class NStuffItFiles final
{
public:
    NStuffItFiles(const NPackJob& job, const NPackInput& input, NFileWriter& out)
        : level(job.level)
        , out(out)
        , mac(job.items, input)
        , packer(input, out)
    {
    }

    // Returns the number of entries in the folder.
    size_t AddFolder(const NPackNode& folder)
    {
        size_t count = 0;
        for(const NPackNode* const node : folder.children)
        {
            if(!node->IsDirectory() && this->mac.IsSide(*node->item))
            {
                continue;
            }
            count++;
            if(!node->IsDirectory())
            {
                AddFile(*node->item);
                continue;
            }
            NEntry& start = this->entries.emplace_back();
            start.mac.name = NMacFile::EncodeName(node->name, NMacPack::MAX_NAME);
            start.mac.kind.fill('\0');
            start.mac.modified = NMacFile::EncodeTime(node->item->modified);
            start.mac.created = start.mac.modified;
            NEntry& end = this->entries.emplace_back();
            end.mac = start.mac;
            start.resource.method = start.data.method = FOLDER_START;
            end.resource.method = end.data.method = FOLDER_END;
            // The sizes of a folder are those of everything in it.
            const size_t first = this->entries.size();
            AddMark(start);
            AddFolder(*node);
            const size_t last = this->entries.size();
            this->packer.AddStep([this, &start, &end, first, last]
                                 {
                                     quint64 size = ENTRY_SIZE;
                                     quint64 dataSize = 0;
                                     quint64 resourceSize = 0;
                                     for(size_t index = first; index < last; index++)
                                     {
                                         const NEntry& entry = this->entries[index];
                                         const bool isFile = entry.data.method < FOLDER_START;
                                         size += ENTRY_SIZE + (isFile ? quint64{ entry.data.packedSize } + entry.resource.packedSize : 0);
                                         dataSize += isFile ? entry.data.size : 0;
                                         resourceSize += isFile ? entry.resource.size : 0;
                                     }
                                     start.data.packedSize = NPackField::Fit<quint32>(size);
                                     start.data.size = NPackField::Fit<quint32>(dataSize);
                                     start.resource.size = NPackField::Fit<quint32>(resourceSize);
                                     this->out.WriteAt(start.offset, MakeHeader(start));
                                     this->out.Write(MakeHeader(end));
                                 });
        }
        return count;
    }

    void Finish()
    {
        this->packer.Finish();
    }

private:
    void AddMark(NEntry& entry)
    {
        this->packer.AddStep([this, &entry]
                             {
                                 entry.offset = this->out.GetPos();
                                 this->out.Write(MakeHeader(entry));
                             });
    }

    void AddFile(const NPackItem& item)
    {
        NEntry& entry = this->entries.emplace_back();
        NMacPack::NSide side = this->mac.Read(item);
        entry.mac = std::move(side.mac);
        const std::span<const quint8> resource(reinterpret_cast<const quint8*>(side.resource.constData()), static_cast<size_t>(side.resource.size()));
        entry.resource.size = NPackField::Fit<quint32>(resource.size());
        entry.resource.crc = NCrc16Checksum::Calculate(0, resource.data(), resource.size());
        entry.packedResource.assign(resource.begin(), resource.end());
        if(!resource.empty())
        {
            NStuffItEncoder encoder(this->level);
            std::vector<quint8> packed = NParallelEncoder::Pack(resource, encoder);
            if(packed.size() < resource.size())
            {
                entry.packedResource = std::move(packed);
                entry.resource.method = METHOD_LZ_HUFFMAN;
            }
        }
        entry.resource.packedSize = static_cast<quint32>(entry.packedResource.size());
        entry.data.size = NPackField::Fit<quint32>(item.size);

        NFilePacker::NFile file;
        file.makeEncoder = [level = this->level]
        {
            return std::make_unique<NStuffItEncoder>(level);
        };
        file.begin = [this, &entry](const bool isPacked)
        {
            entry.data.method = isPacked ? METHOD_LZ_HUFFMAN : METHOD_STORE;
            entry.offset = this->out.GetPos();
            this->out.Write(MakeHeader(entry));
            this->out.Write(entry.packedResource);
        };
        file.look = [&entry](const std::span<const quint8> original)
        {
            entry.data.crc = NCrc16Checksum::Calculate(entry.data.crc, original.data(), original.size());
        };
        file.end = [this, &entry](const NFilePacker::NPlace& place)
        {
            entry.data.packedSize = NPackField::Fit<quint32>(place.size);
            this->out.WriteAt(entry.offset, MakeHeader(entry));
            entry.packedResource = {};
        };
        this->packer.Add(item, std::move(file));
    }

    NPackLevel level;
    NFileWriter& out;
    NMacPack mac;
    std::deque<NEntry> entries; // The steps point to them.
    NFilePacker packer;         // It waits for its steps, so it goes first.
};

}

QStringList NStuffItWriter::GetSuffixes() const
{
    return { QStringLiteral("sit") };
}

void NStuffItWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    out.Write(MakeArchiveHeader(0, 0));
    static_cast<void>(job.GetFiles()); // There are no links.
    const NPackTree tree(job.items);
    NStuffItFiles files(job, input, out);
    const size_t count = files.AddFolder(tree.GetRoot());
    files.Finish();
    out.WriteAt(0, MakeArchiveHeader(NPackField::Fit<quint16>(count), NPackField::Fit<quint32>(out.GetPos())));
}

}
