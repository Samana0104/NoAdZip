#include "NCompactProWriter.h"

#include "NByteBuilder.h"
#include "NCompactEncoder.h"
#include "NCrc32.h"
#include "NCrcEncoder.h"
#include "NMacPack.h"
#include "NPackField.h"
#include "NPackTree.h"
#include "NParallelEncoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint8 IS_FOLDER = 0x80;
constexpr quint8 VOLUME = 1;

class NCompactProFiles final
{
public:
    NCompactProFiles(const NPackJob& job, const NPackInput& input, NFileWriter& out)
        : level(job.level)
        , input(input)
        , out(out)
        , mac(job.items, input)
    {
    }

    // Writes the files of the folder, and adds them to the list. Returns the number of entries, also those in other folders.
    quint16 AddFolder(const NPackNode& folder, NByteBuilder& list)
    {
        size_t count = 0;
        for(const NPackNode* const node : folder.children)
        {
            if(!node->IsDirectory() && this->mac.IsSide(*node->item))
            {
                continue;
            }
            count++;
            if(node->IsDirectory())
            {
                const QByteArray name = NMacFile::EncodeName(node->name, NMacPack::MAX_NAME);
                NByteBuilder inner;
                const quint16 innerCount = AddFolder(*node, inner);
                list.AddU8(static_cast<quint8>(name.size() | IS_FOLDER));
                list.AddBytes(name);
                list.AddBe(innerCount);
                list.AddBytes(inner.GetBytes());
                count += innerCount;
            }
            else
            {
                AddFile(*node->item, list);
            }
        }
        return NPackField::Fit<quint16>(count);
    }

private:
    void AddFile(const NPackItem& item, NByteBuilder& list)
    {
        constexpr quint16 IS_RESOURCE_PACKED = 2;
        constexpr quint16 IS_DATA_PACKED = 4;
        const NMacPack::NSide side = this->mac.Read(item);
        const std::span<const quint8> resource(reinterpret_cast<const quint8*>(side.resource.constData()), static_cast<size_t>(side.resource.size()));
        const quint64 start = this->out.GetPos();
        if(!resource.empty())
        {
            NCompactEncoder encoder(this->level);
            this->out.Write(NParallelEncoder::Pack(resource, encoder));
        }
        const quint64 dataStart = this->out.GetPos();
        NCrcEncoder encoder(std::make_unique<NCompactEncoder>(this->level), this->input.GetMonitor(), NCrc32::Update(0, resource.data(), resource.size()));
        if(item.size > 0)
        {
            const NSourcePtr source = this->input.Open(item);
            NParallelEncoder::Run(*source, encoder, this->out);
        }
        list.AddU8(static_cast<quint8>(side.mac.name.size()));
        list.AddBytes(side.mac.name);
        list.AddU8(VOLUME);
        list.AddBe(NPackField::Fit<quint32>(start));
        list.AddBytes(side.mac.kind);
        list.AddBe(side.mac.created);
        list.AddBe(side.mac.modified);
        list.AddBe(side.mac.flags);
        list.AddBe(~encoder.GetCrc());
        list.AddBe(static_cast<quint16>((resource.empty() ? 0 : IS_RESOURCE_PACKED) | (item.size == 0 ? 0 : IS_DATA_PACKED)));
        list.AddBe(NPackField::Fit<quint32>(resource.size()));
        list.AddBe(NPackField::Fit<quint32>(item.size));
        list.AddBe(NPackField::Fit<quint32>(dataStart - start));
        list.AddBe(NPackField::Fit<quint32>(this->out.GetPos() - dataStart));
    }

    NPackLevel level;
    const NPackInput& input;
    NFileWriter& out;
    NMacPack mac;
};

std::vector<quint8> MakeHeader(const quint32 listPos)
{
    NByteBuilder header;
    header.AddU8(1); // mark
    header.AddU8(VOLUME);
    header.AddBe(quint16{ 0 });
    header.AddBe(listPos);
    const std::vector<quint8> bytes = header.GetBytes();
    return bytes;
}

}

QStringList NCompactProWriter::GetSuffixes() const
{
    return { QStringLiteral("cpt") };
}

void NCompactProWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    static_cast<void>(job.GetFiles()); // There are no links.
    const NPackTree tree(job.items);
    out.Write(MakeHeader(0));
    NCompactProFiles files(job, input, out);
    NByteBuilder entries;
    const quint16 count = files.AddFolder(tree.GetRoot(), entries);
    const quint32 listPos = NPackField::Fit<quint32>(out.GetPos());
    NByteBuilder list;
    list.AddBe(count);
    list.AddU8(0); // comment
    list.AddBytes(entries.GetBytes());
    NByteBuilder crc;
    crc.AddBe(~NCrc32::Update(0, list.GetBytes().data(), list.GetBytes().size()));
    out.Write(crc.GetBytes());
    out.Write(list.GetBytes());
    out.WriteAt(0, MakeHeader(listPos));
}

}
