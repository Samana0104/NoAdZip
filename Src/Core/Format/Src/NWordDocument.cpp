#include "NWordDocument.h"

#include "NByteParser.h"
#include "NDocumentFiles.h"
#include "NNameDecoder.h"
#include "NOfficeArt.h"

namespace NoAdZip
{

namespace
{

// The parts of the text follow each other in this order.
constexpr std::array PART_NAMES{ "document", "footnotes", "headers", "macros", "comments", "endnotes", "text-boxes", "header-text-boxes" };

// Replaces the marks of Word. Fields such as links and page numbers have their code before the text that is shown.
[[nodiscard]] QString CleanText(QStringView text)
{
    enum class NMark : char16_t
    {
        CELL = 0x07,
        LINE = 0x0B,
        PAGE = 0x0C,
        COLUMN = 0x0E,
        FIELD_START = 0x13,
        FIELD_TEXT = 0x14,
        FIELD_END = 0x15,
        HYPHEN = 0x1E,
        SOFT_HYPHEN = 0x1F
    };
    constexpr char16_t FIRST_PRINTABLE = 0x20;
    QString result;
    result.reserve(text.size());
    std::vector<bool> isInCode; // of the fields around this place
    for(qsizetype index = 0; index < text.size(); index++)
    {
        const char16_t letter = text[index].unicode();
        const NMark mark = static_cast<NMark>(letter);
        if(mark == NMark::FIELD_START)
        {
            isInCode.push_back(true);
        }
        else if(mark == NMark::FIELD_TEXT && !isInCode.empty())
        {
            isInCode.back() = false;
        }
        else if(mark == NMark::FIELD_END && !isInCode.empty())
        {
            isInCode.pop_back();
        }
        if(std::ranges::find(isInCode, true) != isInCode.end())
        {
            continue;
        }
        switch(mark)
        {
        case NMark::CELL:
        {
            // shortcut: an empty cell looks like the end of a row, so its row is split. The properties of the paragraphs would tell.
            const bool isRowEnd = index + 1 < text.size() && static_cast<NMark>(text[index + 1].unicode()) == NMark::CELL;
            result += isRowEnd ? QLatin1Char('\n') : QLatin1Char('\t');
            index += isRowEnd ? 1 : 0;
            break;
        }
        case NMark::LINE:
        case NMark::PAGE:
        case NMark::COLUMN:
            result += QLatin1Char('\n');
            break;
        case NMark::HYPHEN:
            result += QLatin1Char('-');
            break;
        case NMark::SOFT_HYPHEN:
            break;
        default:
            if(letter >= FIRST_PRINTABLE || letter == u'\r' || letter == u'\n' || letter == u'\t')
            {
                result += text[index];
            }
            break;
        }
    }
    return result;
}

}

NWordDocument::NWordDocument(const NCompoundStreams& streams, const QString& source)
    : document(streams.value(source + QStringLiteral("WordDocument")))
    , pictures(streams.value(source + QStringLiteral("Data")))
{
    constexpr quint64 FLAGS_OFFSET = 0x0A;
    constexpr quint16 USES_SECOND_TABLE = 0x200;
    const quint16 flags = NByteParser(this->document->ReadBlock(FLAGS_OFFSET, sizeof(quint16))).ReadLe16();
    this->table = streams.value(source + ((flags & USES_SECOND_TABLE) ? QStringLiteral("1Table") : QStringLiteral("0Table")));
    ReadHeader();
}

void NWordDocument::ReadHeader()
{
    static constexpr std::array<quint16, 5> MAGICS{ 0xA5EC, 0xA5DC, 0xA697, 0xA698, 0xA699 }; // The last ones are from the Asian versions of Word 6.
    constexpr quint16 FIRST_NEW_VERSION = 0xC1;
    constexpr quint16 IS_COMPLEX = 0x4;
    constexpr quint16 IS_ENCRYPTED = 0x100;
    constexpr quint16 IS_WIDE = 0x1000;
    constexpr quint16 IS_OBFUSCATED = 0x8000;
    constexpr quint64 TEXT_START_OFFSET = 0x18;
    constexpr quint64 SIZES_OFFSET = 0x4C;
    constexpr quint64 OLD_SIZES_OFFSET = 0x34;
    constexpr quint64 PIECES_OFFSET = 0x1A2;
    constexpr quint64 OLD_PIECES_OFFSET = 0x160;
    constexpr quint64 HEADER_SIZE = 0x1AA;
    constexpr quint64 PLAIN_SIZE = 68; // never encrypted
    constexpr qsizetype CIPHER_BLOCK_SIZE = 512;
    NByteParser header(this->document->Peek(0, HEADER_SIZE));
    if(std::ranges::find(MAGICS, header.ReadLe16()) == MAGICS.end())
    {
        ThrowDamaged();
    }
    this->isOld = header.ReadLe16() < FIRST_NEW_VERSION;
    header.Skip(sizeof(quint16));
    this->codePage = NDocumentFiles::GetPage(header.ReadLe16());
    header.Skip(sizeof(quint16));
    const quint16 flags = header.ReadLe16();
    header.Skip(sizeof(quint16));
    const quint32 cipherSize = header.ReadLe32();
    if(flags & IS_ENCRYPTED)
    {
        if(this->isOld || (flags & IS_OBFUSCATED) || !this->table)
        {
            ThrowUnsupported(QStringLiteral("Office encryption"));
        }
        const NOfficeRecordCipher cipher(this->table->ReadBlock(0, cipherSize), *this->document);
        const auto decrypt = [&cipher](NFileReaderPtr& stream, quint64 plainSize)
        {
            QByteArray data = NDocumentFiles::Read(*stream);
            const QByteArray plain = data.first(static_cast<qsizetype>(std::min(plainSize, stream->GetSize())));
            cipher.Decrypt(data, CIPHER_BLOCK_SIZE);
            data.replace(0, plain.size(), plain);
            stream = NDocumentFiles::Wrap(stream, data);
        };
        decrypt(this->document, PLAIN_SIZE);
        decrypt(this->table, cipherSize);
        if(this->pictures)
        {
            decrypt(this->pictures, 0);
        }
        header = NByteParser(this->document->Peek(0, HEADER_SIZE));
    }

    header.Seek(TEXT_START_OFFSET);
    const quint32 textStart = header.ReadLe32();
    const quint32 textEnd = header.ReadLe32();
    header.Seek(this->isOld ? OLD_SIZES_OFFSET : SIZES_OFFSET);
    std::ranges::generate_n(std::back_inserter(this->partSizes), PART_NAMES.size(), [&header]
                            {
                                const quint32 size = header.ReadLe32();
                                return size;
                            });
    header.Seek(this->isOld ? OLD_PIECES_OFFSET : PIECES_OFFSET);
    const quint32 listOffset = header.ReadLe32();
    const quint32 listSize = header.ReadLe32();
    const bool hasPieces = !this->isOld || (flags & IS_COMPLEX);
    if(hasPieces)
    {
        const NFileReaderPtr& stream = this->isOld ? this->document : this->table;
        if(!stream)
        {
            ThrowDamaged();
        }
        ReadPieces(stream->ReadBlock(listOffset, listSize));
    }
    else if(textEnd > textStart)
    {
        const bool isWide = (flags & IS_WIDE) != 0;
        this->pieces.push_back({ textStart, (textEnd - textStart) / (isWide ? 2 : 1), isWide });
    }
}

void NWordDocument::ReadPieces(const QByteArray& list)
{
    constexpr quint8 PROPERTIES = 1;
    constexpr quint8 PIECES = 2;
    constexpr quint32 IS_NARROW = 0x40000000;
    constexpr quint32 PIECE_SIZE = 8;
    NByteParser parser(list);
    quint8 kind = parser.ReadU8();
    while(kind == PROPERTIES)
    {
        parser.Skip(parser.ReadLe16());
        kind = parser.ReadU8();
    }
    if(kind != PIECES)
    {
        ThrowDamaged();
    }
    const quint32 size = parser.ReadLe32();
    const quint32 count = (size - std::min<quint32>(size, sizeof(quint32))) / (sizeof(quint32) + PIECE_SIZE);
    std::vector<quint32> starts;
    std::ranges::generate_n(std::back_inserter(starts), std::min<quint64>(count + 1, parser.GetLeft() / sizeof(quint32)), [&parser]
                            {
                                const quint32 start = parser.ReadLe32();
                                return start;
                            });
    for(size_t index = 0; index + 1 < starts.size(); index++)
    {
        parser.Skip(sizeof(quint16));
        const quint32 place = parser.ReadLe32();
        parser.Skip(sizeof(quint16));
        if(starts[index + 1] < starts[index])
        {
            ThrowDamaged();
        }
        NPiece piece;
        piece.count = starts[index + 1] - starts[index];
        piece.isWide = !this->isOld && !(place & IS_NARROW);
        const quint32 offset = place & ~IS_NARROW;
        piece.offset = piece.isWide || this->isOld ? offset : offset / 2;
        this->pieces.push_back(piece);
    }
}

QString NWordDocument::ReadText() const
{
    constexpr qsizetype MAX_LETTERS = 256 * 1024 * 1024; // pieces can lie over each other
    QString text;
    for(const NPiece& piece : this->pieces)
    {
        const QByteArray bytes = this->document->Peek(piece.offset, static_cast<size_t>(std::min(piece.count * quint64{ piece.isWide ? 2U : 1U }, this->document->GetSize())));
        text += piece.isWide ? NNameDecoder::DecodeUtf16(bytes) : NDocumentFiles::DecodePage(bytes, this->isOld ? this->codePage : NNameDecoder::WESTERN);
        if(text.size() > MAX_LETTERS)
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
    }
    return text;
}

void NWordDocument::AddFiles(NPackedReader& reader, const QString& folder) const
{
    const QString text = ReadText();
    qsizetype start = 0;
    for(size_t part = 0; part < PART_NAMES.size() && start < text.size(); part++)
    {
        const qsizetype size = std::min<qsizetype>(this->partSizes[part], text.size() - start);
        NDocumentFiles::AddText(reader, folder + QLatin1StringView(PART_NAMES[part]) + QStringLiteral(".txt"), CleanText(QStringView(text).sliced(start, size)));
        start += size;
    }
    int number = 0;
    for(const NFileReaderPtr& stream : { this->pictures, this->document })
    {
        if(stream)
        {
            NOfficeArt::AddPictures(reader, stream, folder + QStringLiteral("images/"), number);
        }
    }
}

}
