#include "NBootFormat.h"

#include "NBootImage.h"
#include "NGamePack.h"

namespace NoAdZip
{

namespace
{

class NBootParser final
{
public:
    explicit NBootParser(const QByteArray& head)
        : head(head)
    {
    }

    [[nodiscard]] NBootImage Parse()
    {
        constexpr quint64 VERSION_POS = 40;
        const QByteArray magic = this->head.ReadBytes(static_cast<quint64>(NBootImage::MAGIC.size()));
        if(magic == NBootImage::VENDOR_MAGIC)
        {
            ParseVendor();
        }
        else
        {
            const quint64 start = this->head.GetPos();
            this->head.Seek(VERSION_POS);
            const quint32 version = this->head.ReadLe32();
            this->head.Seek(start);
            // Before there were versions, the size of a list for the hardware was at this place.
            if(version == NBootImage::FIRST_NEW_VERSION || version == NBootImage::FIRST_NEW_VERSION + 1)
            {
                ParseNew();
            }
            else
            {
                ParseOld(version);
            }
        }
        return this->image;
    }

private:
    quint32 AddNumber(const QString& name)
    {
        const quint32 number = this->head.ReadLe32();
        this->image.values.push_back({ name, number, {} });
        return number;
    }

    void AddWide(const QString& name)
    {
        this->image.values.push_back({ name, this->head.ReadLe64(), {} });
    }

    void AddText(const QString& name, const QByteArray& text)
    {
        this->image.values.push_back({ name, 0, QString::fromUtf8(text) });
    }

    // Every part starts on a new page.
    void AddPart(const QString& name, quint64 size)
    {
        if(size > 0)
        {
            this->image.parts.push_back({ name, this->next, size });
        }
        this->next += (size + this->image.pageSize - 1) / this->image.pageSize * this->image.pageSize;
    }

    void SetPage(quint32 size)
    {
        constexpr quint32 MAX_PAGE = 1024 * 1024;
        if(!std::has_single_bit(size) || size > MAX_PAGE)
        {
            ThrowDamaged();
        }
        this->image.pageSize = size;
        this->next = size;
    }

    void ParseOld(quint32 version)
    {
        constexpr quint32 FIRST_WITH_TABLE = 2;
        const quint32 kernelSize = this->head.ReadLe32();
        AddNumber(QStringLiteral("kernel_address"));
        const quint32 diskSize = this->head.ReadLe32();
        AddNumber(QStringLiteral("ramdisk_address"));
        const quint32 secondSize = this->head.ReadLe32();
        AddNumber(QStringLiteral("second_address"));
        AddNumber(QStringLiteral("tags_address"));
        SetPage(AddNumber(QStringLiteral("page_size")));
        this->head.Skip(sizeof(quint32));
        const bool isOldest = version > FIRST_WITH_TABLE;
        this->image.values.push_back({ QStringLiteral("version"), isOldest ? 0 : version, {} });
        AddNumber(QStringLiteral("os_version"));
        AddText(QStringLiteral("name"), NGamePack::ReadName(this->head, NBootImage::NAME_SIZE));
        QByteArray command = NGamePack::ReadName(this->head, NBootImage::COMMAND_SIZE);
        this->head.Skip(NBootImage::HASH_SIZE);
        command += NGamePack::ReadName(this->head, NBootImage::MORE_COMMAND_SIZE);
        AddText(QStringLiteral("command"), command);
        AddPart(QStringLiteral("kernel"), kernelSize);
        AddPart(QStringLiteral("ramdisk"), diskSize);
        AddPart(QStringLiteral("second"), secondSize);
        if(isOldest)
        {
            AddPart(QStringLiteral("dt"), version);
        }
        else if(version > 0)
        {
            AddPart(QStringLiteral("recovery_dtbo"), this->head.ReadLe32());
            this->head.Skip(sizeof(quint64) + sizeof(quint32)); // place, size of the header
            if(version >= FIRST_WITH_TABLE)
            {
                const quint32 tableSize = this->head.ReadLe32();
                AddWide(QStringLiteral("dtb_address"));
                AddPart(QStringLiteral("dtb"), tableSize);
            }
        }
    }

    void ParseNew()
    {
        constexpr quint64 RESERVED = 16;
        constexpr quint64 COMMAND = NBootImage::COMMAND_SIZE + NBootImage::MORE_COMMAND_SIZE;
        const quint32 kernelSize = this->head.ReadLe32();
        const quint32 diskSize = this->head.ReadLe32();
        AddNumber(QStringLiteral("os_version"));
        this->head.Skip(sizeof(quint32) + RESERVED); // size of the header
        const quint32 version = AddNumber(QStringLiteral("version"));
        AddText(QStringLiteral("command"), NGamePack::ReadName(this->head, COMMAND));
        SetPage(NBootImage::NEW_PAGE_SIZE);
        AddPart(QStringLiteral("kernel"), kernelSize);
        AddPart(QStringLiteral("ramdisk"), diskSize);
        AddPart(QStringLiteral("signature"), version > NBootImage::FIRST_NEW_VERSION ? this->head.ReadLe32() : 0);
    }

    void ParseVendor()
    {
        constexpr quint32 TABLE_VERSION = 4;
        const quint32 version = AddNumber(QStringLiteral("version"));
        const quint32 pageSize = AddNumber(QStringLiteral("page_size"));
        AddNumber(QStringLiteral("kernel_address"));
        AddNumber(QStringLiteral("ramdisk_address"));
        const quint32 diskSize = this->head.ReadLe32();
        AddText(QStringLiteral("command"), NGamePack::ReadName(this->head, NBootImage::VENDOR_COMMAND_SIZE));
        AddNumber(QStringLiteral("tags_address"));
        AddText(QStringLiteral("name"), NGamePack::ReadName(this->head, NBootImage::NAME_SIZE));
        const quint32 headSize = this->head.ReadLe32();
        const quint32 tableSize = this->head.ReadLe32();
        AddWide(QStringLiteral("dtb_address"));
        SetPage(pageSize);
        this->next = (quint64{ headSize } + pageSize - 1) / pageSize * pageSize;
        AddPart(QStringLiteral("vendor_ramdisk"), diskSize);
        AddPart(QStringLiteral("dtb"), tableSize);
        if(version >= TABLE_VERSION)
        {
            const quint32 listSize = this->head.ReadLe32();
            this->head.Skip(2 * sizeof(quint32)); // number of items, size of an item
            AddPart(QStringLiteral("vendor_ramdisk_table"), listSize);
            AddPart(QStringLiteral("bootconfig"), this->head.ReadLe32());
        }
    }

    NByteParser head;
    NBootImage image;
    quint64 next = 0;
};

}

QStringList NBootFormat::GetSuffixes() const
{
    return { QStringLiteral("boot"), QStringLiteral("img") };
}

bool NBootFormat::IsMatch(const NFileReader& file) const
{
    const QByteArray magic = file.Peek(0, static_cast<size_t>(NBootImage::MAGIC.size()));
    const bool isMatch = magic == NBootImage::MAGIC || magic == NBootImage::VENDOR_MAGIC;
    return isMatch;
}

NArchiveReaderPtr NBootFormat::Open(const NFileReaderPtr& file) const
{
    constexpr quint64 HEAD_SIZE = 4096;
    QByteArray head = file->Peek(0, HEAD_SIZE);
    head.resize(HEAD_SIZE, '\0');
    const bool isVendor = head.startsWith(NBootImage::VENDOR_MAGIC);
    const NBootImage image = NBootParser(head).Parse();
    auto reader = std::make_unique<NPackedReader>();
    QString text = isVendor ? QStringLiteral("type: vendor_boot\n") : QStringLiteral("type: boot\n");
    for(const NBootImage::NValue& value : image.values)
    {
        const bool isAddress = value.name.endsWith(QStringLiteral("address"));
        const QString number = isAddress ? QStringLiteral("0x") + QString::number(value.number, 16) : QString::number(value.number);
        text += value.name + QStringLiteral(": ") + (value.name == QStringLiteral("name") || value.name == QStringLiteral("command") ? value.text : number) + QLatin1Char('\n');
    }
    NGamePack::AddText(*reader, QStringLiteral("boot.txt"), text.toUtf8());
    for(const NBootImage::NPart& part : image.parts)
    {
        NGamePack::AddStored(*reader, file, part.name, { part.offset, part.size });
    }
    return reader;
}

}
