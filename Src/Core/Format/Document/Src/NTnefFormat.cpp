#include "NTnefFormat.h"

#include <QHash>

#include "NByteParser.h"
#include "NDocumentFiles.h"
#include "NGamePack.h"
#include "NNameDecoder.h"
#include "NOutlookItem.h"
#include "NUniquePaths.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 MAGIC = 0x223E9F78;
constexpr quint32 TAG_SUBJECT = 0x00018004;
constexpr quint32 TAG_TEXT = 0x0002800C;
constexpr quint32 TAG_PAGE = 0x00069007;
constexpr quint32 TAG_MAIL_VALUES = 0x00069003;
constexpr quint32 TAG_FILE_START = 0x00069002;
constexpr quint32 TAG_FILE_TITLE = 0x00018010;
constexpr quint32 TAG_FILE_DATA = 0x0006800F;
constexpr quint32 TAG_FILE_VALUES = 0x00069005;

using NValues = QHash<quint32, QByteArray>; // by number and type

// A list of values. Most of them are aligned to four bytes.
NValues ReadValues(const QByteArray& data)
{
    constexpr quint16 MANY_FLAG = 0x1000;
    constexpr quint16 FIRST_NAMED = 0x8000;
    constexpr quint64 ID_SIZE = 16;
    constexpr quint64 ALIGNMENT = 4;
    NByteParser parser(data);
    const auto align = [&parser]
    {
        parser.Skip(std::min((ALIGNMENT - parser.GetPos() % ALIGNMENT) % ALIGNMENT, parser.GetLeft()));
    };
    const auto isText = [](quint16 type)
    {
        return type == NOutlookItem::OBJECT || type == NOutlookItem::BYTE_TEXT || type == NOutlookItem::WIDE_TEXT || type == NOutlookItem::BINARY;
    };
    NValues values;
    const quint32 count = parser.ReadLe32();
    for(quint32 index = 0; index < count && parser.GetLeft() > 0; index++)
    {
        const quint16 type = parser.ReadLe16();
        const quint16 number = parser.ReadLe16();
        if(number >= FIRST_NAMED)
        {
            parser.Skip(ID_SIZE);
            const bool hasName = parser.ReadLe32() != 0;
            const quint32 sizeOrNumber = parser.ReadLe32();
            parser.Skip(hasName ? sizeOrNumber : 0);
            align();
        }
        const quint16 plainType = type & ~MANY_FLAG;
        const bool isMany = plainType != type;
        const quint32 valueCount = isMany || isText(plainType) ? parser.ReadLe32() : 1;
        for(quint32 valueIndex = 0; valueIndex < valueCount && parser.GetLeft() > 0; valueIndex++)
        {
            quint64 size = 0;
            if(isText(plainType))
            {
                size = parser.ReadLe32();
            }
            else
            {
                constexpr std::array<quint16, 6> LONG_TYPES{ 0x0005, 0x0006, 0x0007, 0x0014, NOutlookItem::TIME, 0x0000 };
                constexpr quint16 CLASS_ID = 0x0048;
                size = std::ranges::find(LONG_TYPES, plainType) != LONG_TYPES.end() ? sizeof(quint64) : sizeof(quint32);
                size = plainType == CLASS_ID ? ID_SIZE : size;
            }
            const QByteArray value = parser.ReadBytes(size);
            align();
            values.insert(quint32{ number } << 16 | plainType, value);
        }
    }
    return values;
}

class NTnefParser final
{
public:
    explicit NTnefParser(NFileReaderPtr file)
        : file(std::move(file))
    {
    }

    [[nodiscard]] NArchiveReaderPtr Parse()
    {
        constexpr quint64 HEAD_SIZE = 6;
        constexpr quint64 ITEM_HEAD = 9;
        NByteParser parser(NDocumentFiles::Read(*this->file));
        parser.Skip(HEAD_SIZE);
        bool isGood = true;
        while(isGood && parser.GetLeft() >= ITEM_HEAD)
        {
            const quint8 level = parser.ReadU8(); // of the mail, or of an attached file
            const quint32 tag = parser.ReadLe32();
            const quint32 size = parser.ReadLe32();
            isGood = (level == 1 || level == 2) && size <= parser.GetLeft();
            if(!isGood)
            {
                this->reader->SetListError(NArchiveError(NArchiveErrorKind::DAMAGED));
                continue;
            }
            const QByteArray data = parser.ReadBytes(size);
            parser.Skip(std::min<quint64>(sizeof(quint16), parser.GetLeft())); // checksum
            ReadItem(tag, data);
        }
        FinishFile();
        const NOutlookItem mail([this](quint16 number, quint16 type)
                                {
                                    return this->mailValues.value(quint32{ number } << 16 | type);
                                });
        mail.AddTexts(*this->reader, QString());
        return std::move(this->reader);
    }

private:
    void ReadItem(quint32 tag, const QByteArray& data)
    {
        const auto addOld = [this, &data](quint16 number)
        {
            const quint32 key = quint32{ number } << 16;
            if(!this->mailValues.contains(key | NOutlookItem::BYTE_TEXT))
            {
                this->mailValues.insert(key | NOutlookItem::BYTE_TEXT, data);
            }
        };
        switch(tag)
        {
        case TAG_SUBJECT:
        {
            addOld(NOutlookItem::SUBJECT);
            break;
        }
        case TAG_TEXT:
        {
            addOld(NOutlookItem::TEXT);
            break;
        }
        case TAG_PAGE:
        {
            this->mailValues.insert(quint32{ NOutlookItem::TEXT_PAGE } << 16 | NOutlookItem::NUMBER, data.left(sizeof(quint32)));
            break;
        }
        case TAG_MAIL_VALUES:
        {
            this->mailValues.insert(ReadValues(data));
            break;
        }
        case TAG_FILE_START:
        {
            FinishFile();
            this->hasFile = true;
            break;
        }
        case TAG_FILE_TITLE:
        {
            this->title = NNameDecoder::Decode(data.left(std::max<qsizetype>(data.indexOf('\0'), 0)));
            break;
        }
        case TAG_FILE_DATA:
        {
            this->fileData = data;
            break;
        }
        case TAG_FILE_VALUES:
        {
            this->fileValues = ReadValues(data);
            break;
        }
        default:
        {
            break;
        }
        }
    }

    void FinishFile()
    {
        if(!this->hasFile)
        {
            return;
        }
        constexpr qsizetype ID_SIZE = 16; // in front of an object
        const NOutlookItem item([this](quint16 number, quint16 type)
                                {
                                    return this->fileValues.value(quint32{ number } << 16 | type);
                                });
        QString name = item.GetFileName();
        name = name.isEmpty() ? this->title : name;
        name = name.isEmpty() ? QStringLiteral("attachment") : name;
        const QByteArray value = this->fileValues.value(quint32{ NOutlookItem::ATTACHED_DATA } << 16 | NOutlookItem::BINARY);
        QByteArray data = this->fileData.isEmpty() ? value : this->fileData;
        const QByteArray object = this->fileValues.value(quint32{ NOutlookItem::ATTACHED_DATA } << 16 | NOutlookItem::OBJECT).mid(ID_SIZE);
        if(data.isEmpty() && !object.isEmpty())
        {
            data = object;
            name += data.startsWith(QByteArray::fromHex("789F3E22")) ? QStringLiteral(".tnef") : QString(); // another mail. It can be opened like this one.
        }
        const QString path = this->paths.Make(NGamePack::CleanPath(QStringLiteral("attachments/") + name));
        NGamePack::AddText(*this->reader, path, data);
        this->hasFile = false;
        this->title.clear();
        this->fileData.clear();
        this->fileValues.clear();
    }

    NFileReaderPtr file;
    std::unique_ptr<NPackedReader> reader = std::make_unique<NPackedReader>();
    NValues mailValues;
    NValues fileValues;
    QByteArray fileData;
    QString title;
    bool hasFile = false;
    NUniquePaths paths;
};

}

QStringList NTnefFormat::GetSuffixes() const
{
    return { QStringLiteral("tnef") };
}

bool NTnefFormat::IsMatch(const NFileReader& file) const
{
    const QByteArray head = file.Peek(0, sizeof(quint32));
    const bool isMatch = head.size() == sizeof(quint32) && NByteParser(head).ReadLe32() == MAGIC;
    return isMatch;
}

NArchiveReaderPtr NTnefFormat::Open(const NFileReaderPtr& file) const
{
    NArchiveReaderPtr reader = NTnefParser(file).Parse();
    return reader;
}

}
