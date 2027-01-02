#include "NBootWriter.h"

#include <QCryptographicHash>

#include "NArchiveError.h"
#include "NBootImage.h"
#include "NByteBuilder.h"
#include "NPackField.h"

namespace NoAdZip
{

namespace
{

constexpr QLatin1StringView SETTINGS{ "bootSettings" };
// In the order of the image, without the two that only the vendor's image has
constexpr std::array<QLatin1StringView, 7> PARTS{ QLatin1StringView("kernel"), QLatin1StringView("ramdisk"), QLatin1StringView("second"), QLatin1StringView("recovery_dtbo"), QLatin1StringView("dt"), QLatin1StringView("dtb"), QLatin1StringView("signature") };
constexpr std::array<QLatin1StringView, 4> VENDOR_PARTS{ QLatin1StringView("vendor_ramdisk"), QLatin1StringView("dtb"), QLatin1StringView("vendor_ramdisk_table"), QLatin1StringView("bootconfig") };
constexpr quint32 TABLE_VERSION = 2; // from here on, old images have a place for the list of the hardware

class NBootBuilder final
{
public:
    NBootBuilder(const NPackJob& job, const NPackInput& input)
        : job(job)
        , input(input)
    {
        const NPackItem* const file = job.FindFile(SETTINGS);
        const QString text = file ? QString::fromUtf8(input.Read(*file)) : QString();
        for(const QString& line : text.split(QLatin1Char('\n')))
        {
            this->values.insert(line.section(QLatin1Char(':'), 0, 0).trimmed(), line.section(QLatin1Char(':'), 1).trimmed());
        }
    }

    void Write(NFileWriter& out)
    {
        const bool isVendor = this->values.value(QStringLiteral("type")) == QStringLiteral("vendor_boot") || this->job.FindFile(VENDOR_PARTS[0]) != nullptr;
        const quint32 version = static_cast<quint32>(GetNumber(QStringLiteral("version"), isVendor ? NBootImage::FIRST_NEW_VERSION : 0));
        const bool isNew = !isVendor && version >= NBootImage::FIRST_NEW_VERSION;
        constexpr quint32 USUAL_PAGE = 2048;
        constexpr quint32 MAX_PAGE = 1024 * 1024;
        const quint32 pageSize = isNew ? NBootImage::NEW_PAGE_SIZE : static_cast<quint32>(GetNumber(QStringLiteral("page_size"), isVendor ? NBootImage::NEW_PAGE_SIZE : USUAL_PAGE));
        if(!std::has_single_bit(pageSize) || pageSize < USUAL_PAGE || pageSize > MAX_PAGE)
        {
            ThrowUnsupported(QStringLiteral("page_size"));
        }
        const NByteBuilder head = isVendor ? MakeVendor(version, pageSize) : isNew ? MakeNew(version)
                                                                                   : MakeOld(version, pageSize);
        out.Write(head.GetBytes());
        const auto align = [&out, pageSize]
        {
            out.Write(std::vector<quint8>(static_cast<size_t>((0 - out.GetPos()) % pageSize)));
        };
        align();
        const auto write = [this, &out, &align](QLatin1StringView name)
        {
            const NPackItem* const part = this->job.FindFile(name);
            if(part != nullptr)
            {
                this->input.Copy(*part, out);
                align();
            }
        };
        if(isVendor)
        {
            std::ranges::for_each(VENDOR_PARTS, write);
        }
        else
        {
            std::ranges::for_each(PARTS, write);
        }
    }

private:
    [[nodiscard]] quint64 GetNumber(const QString& name, quint64 usual) const
    {
        constexpr int ANY_BASE = 0; // 0x means 16
        bool isNumber = false;
        const quint64 number = this->values.value(name).toULongLong(&isNumber, ANY_BASE);
        return isNumber ? number : usual;
    }

    [[nodiscard]] quint32 GetSize(QLatin1StringView name) const
    {
        const NPackItem* const part = this->job.FindFile(name);
        const quint32 size = part ? NPackField::Fit<quint32>(part->size) : 0;
        return size;
    }

    [[nodiscard]] QByteArray GetText(const QString& name, quint64 size) const
    {
        const QByteArray text = this->values.value(name).toUtf8();
        if(static_cast<quint64>(text.size()) >= size)
        {
            ThrowUnsupported(name);
        }
        const QByteArray padded = NPackField::Pad(text, static_cast<qsizetype>(size));
        return padded;
    }

    // Phones show this hash, but do not check it.
    [[nodiscard]] QByteArray MakeHash(quint32 version) const
    {
        QCryptographicHash hash(QCryptographicHash::Sha1);
        for(const QLatin1StringView name : PARTS)
        {
            const NPackItem* const part = this->job.FindFile(name);
            const bool isUsual = name == PARTS[0] || name == PARTS[1] || name == PARTS[2];
            const bool isInVersion = (name == PARTS[3] && version > 0) || (name == PARTS[5] && version >= TABLE_VERSION);
            if(part != nullptr || isUsual || isInVersion)
            {
                const quint32 size = qToLittleEndian(GetSize(name));
                if(part != nullptr)
                {
                    const NSourcePtr source = this->input.Open(*part);
                    std::vector<quint8> buffer(1024 * 1024);
                    for(size_t count = source->ReadFully(buffer.data(), buffer.size()); count > 0; count = source->ReadFully(buffer.data(), buffer.size()))
                    {
                        hash.addData(QByteArrayView(buffer.data(), static_cast<qsizetype>(count)));
                    }
                }
                hash.addData(QByteArrayView(reinterpret_cast<const char*>(&size), sizeof(size)));
            }
        }
        const QByteArray padded = NPackField::Pad(hash.result(), static_cast<qsizetype>(NBootImage::HASH_SIZE));
        return padded;
    }

    [[nodiscard]] NByteBuilder MakeOld(quint32 version, quint32 pageSize) const
    {
        constexpr std::array<quint32, 3> HEAD_SIZES{ 0, 1648, 1660 };
        constexpr quint32 KERNEL_ADDRESS = 0x10008000;
        constexpr quint32 DISK_ADDRESS = 0x11000000;
        constexpr quint32 SECOND_ADDRESS = 0x10F00000;
        constexpr quint32 TAGS_ADDRESS = 0x10000100;
        const auto addNumber = [this](NByteBuilder& head, const char* name, quint64 usual)
        {
            head.AddLe(NPackField::Fit<quint32>(GetNumber(QLatin1StringView(name), usual)));
        };
        NByteBuilder head;
        head.AddBytes(QByteArray(NBootImage::MAGIC.data()));
        head.AddLe(GetSize(PARTS[0]));
        addNumber(head, "kernel_address", KERNEL_ADDRESS);
        head.AddLe(GetSize(PARTS[1]));
        addNumber(head, "ramdisk_address", DISK_ADDRESS);
        head.AddLe(GetSize(PARTS[2]));
        addNumber(head, "second_address", SECOND_ADDRESS);
        addNumber(head, "tags_address", TAGS_ADDRESS);
        head.AddLe(pageSize);
        const quint32 oldTable = GetSize(PARTS[4]);
        head.AddLe(oldTable > 0 ? oldTable : version);
        addNumber(head, "os_version", 0);
        head.AddBytes(GetText(QStringLiteral("name"), NBootImage::NAME_SIZE));
        const QByteArray command = GetText(QStringLiteral("command"), NBootImage::COMMAND_SIZE + NBootImage::MORE_COMMAND_SIZE - 1);
        constexpr qsizetype FIRST = static_cast<qsizetype>(NBootImage::COMMAND_SIZE) - 1;
        head.AddBytes(command.left(FIRST) + '\0');
        head.AddBytes(MakeHash(version));
        head.AddBytes(NPackField::Pad(command.mid(FIRST), static_cast<qsizetype>(NBootImage::MORE_COMMAND_SIZE)));
        if(version > 0)
        {
            const auto round = [pageSize](quint64 size)
            {
                return (size + pageSize - 1) / pageSize * pageSize;
            };
            const quint64 place = pageSize + round(GetSize(PARTS[0])) + round(GetSize(PARTS[1])) + round(GetSize(PARTS[2]));
            head.AddLe(GetSize(PARTS[3]));
            head.AddLe(GetSize(PARTS[3]) > 0 ? place : quint64{ 0 });
            head.AddLe(HEAD_SIZES[version]);
        }
        if(version >= TABLE_VERSION)
        {
            head.AddLe(GetSize(PARTS[5]));
            head.AddLe(GetNumber(QStringLiteral("dtb_address"), 0));
        }
        return head;
    }

    [[nodiscard]] NByteBuilder MakeNew(quint32 version) const
    {
        constexpr quint32 HEAD_SIZE = 1580;
        constexpr qsizetype RESERVED = 16;
        constexpr quint32 LAST_VERSION = 4;
        if(version > LAST_VERSION)
        {
            ThrowUnsupported(QStringLiteral("version"));
        }
        const bool hasSignature = version > NBootImage::FIRST_NEW_VERSION;
        NByteBuilder head;
        head.AddBytes(QByteArray(NBootImage::MAGIC.data()));
        head.AddLe(GetSize(PARTS[0]));
        head.AddLe(GetSize(PARTS[1]));
        head.AddLe(NPackField::Fit<quint32>(GetNumber(QStringLiteral("os_version"), 0)));
        head.AddLe(static_cast<quint32>(HEAD_SIZE + (hasSignature ? sizeof(quint32) : 0)));
        head.AddBytes(QByteArray(RESERVED, '\0'));
        head.AddLe(version);
        head.AddBytes(GetText(QStringLiteral("command"), NBootImage::COMMAND_SIZE + NBootImage::MORE_COMMAND_SIZE));
        if(hasSignature)
        {
            head.AddLe(GetSize(PARTS[6]));
        }
        return head;
    }

    [[nodiscard]] NByteBuilder MakeVendor(quint32 version, quint32 pageSize) const
    {
        constexpr quint32 HEAD_SIZE = 2112;
        constexpr quint32 TABLE_HEAD_SIZE = 2128;
        constexpr quint32 ITEM_SIZE = 108;
        NByteBuilder head;
        head.AddBytes(QByteArray(NBootImage::VENDOR_MAGIC.data()));
        head.AddLe(version);
        head.AddLe(pageSize);
        head.AddLe(NPackField::Fit<quint32>(GetNumber(QStringLiteral("kernel_address"), 0)));
        head.AddLe(NPackField::Fit<quint32>(GetNumber(QStringLiteral("ramdisk_address"), 0)));
        head.AddLe(GetSize(VENDOR_PARTS[0]));
        head.AddBytes(GetText(QStringLiteral("command"), NBootImage::VENDOR_COMMAND_SIZE));
        head.AddLe(NPackField::Fit<quint32>(GetNumber(QStringLiteral("tags_address"), 0)));
        head.AddBytes(GetText(QStringLiteral("name"), NBootImage::NAME_SIZE));
        const bool hasTable = version > NBootImage::FIRST_NEW_VERSION;
        head.AddLe(hasTable ? TABLE_HEAD_SIZE : HEAD_SIZE);
        head.AddLe(GetSize(VENDOR_PARTS[1]));
        head.AddLe(GetNumber(QStringLiteral("dtb_address"), 0));
        if(hasTable)
        {
            const quint32 listSize = GetSize(VENDOR_PARTS[2]);
            head.AddLe(listSize);
            head.AddLe(listSize / ITEM_SIZE);
            head.AddLe(ITEM_SIZE);
            head.AddLe(GetSize(VENDOR_PARTS[3]));
        }
        return head;
    }

    const NPackJob& job;
    const NPackInput& input;
    QHash<QString, QString> values;
};

}

QStringList NBootWriter::GetSuffixes() const
{
    return { QStringLiteral("boot") };
}

QList<NPackSlot> NBootWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    QList<NPackSlot> places{ { .key = SETTINGS, .kind = NSlotKind::ONE_FILE, .patterns = { QStringLiteral("/boot.txt") }, .choices = {}, .value = {} } };
    const auto add = [&places](QLatin1StringView name)
    {
        const bool isKnown = std::ranges::any_of(places, [name](const NPackSlot& place)
                                                 {
                                                     return place.key == name;
                                                 });
        if(!isKnown)
        {
            places.push_back({ .key = name, .kind = NSlotKind::ONE_FILE, .patterns = { QLatin1Char('/') + name }, .choices = {}, .value = {} });
        }
    };
    std::ranges::for_each(PARTS, add);
    std::ranges::for_each(VENDOR_PARTS, add);
    return places;
}

bool NBootWriter::IsFolderRoot([[maybe_unused]] const QString& suffix) const
{
    return true;
}

void NBootWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    NBootBuilder(job, input).Write(out);
}

}
