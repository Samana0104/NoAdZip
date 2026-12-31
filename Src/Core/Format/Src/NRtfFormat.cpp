#include "NRtfFormat.h"

#include "NByteParser.h"
#include "NDocumentFiles.h"
#include "NGamePack.h"
#include "NNameDecoder.h"
#include "NOfficeArt.h"
#include "NOfficeFiles.h"

namespace NoAdZip
{

namespace
{

constexpr QByteArrayView MAGIC{ "{\\rtf" };

[[nodiscard]] unsigned GetFontPage(int charset)
{
    struct NPage
    {
        int charset;
        unsigned page;
    };
    static constexpr std::array PAGES{ NPage{ 0, 1252 }, NPage{ 128, 932 }, NPage{ 129, 949 }, NPage{ 130, 1361 }, NPage{ 134, 936 }, NPage{ 136, 950 }, NPage{ 161, 1253 }, NPage{ 162, 1254 }, NPage{ 163, 1258 }, NPage{ 177, 1255 }, NPage{ 178, 1256 }, NPage{ 186, 1257 }, NPage{ 204, 1251 }, NPage{ 222, 874 }, NPage{ 238, 1250 } };
    const auto found = std::ranges::find(PAGES, charset, &NPage::charset);
    const unsigned page = found == PAGES.end() ? 0 : found->page;
    return page;
}

class NRtfParser final
{
public:
    explicit NRtfParser(NFileReaderPtr file)
        : file(std::move(file))
        , data(NDocumentFiles::Read(*this->file))
    {
    }

    [[nodiscard]] NArchiveReaderPtr Parse()
    {
        while(this->position < this->data.size())
        {
            ReadNext();
        }
        FinishText();
        const std::array names{ QStringLiteral("document.txt"), QStringLiteral("headers.txt"), QStringLiteral("comments.txt") };
        for(size_t index = 0; index < names.size(); index++)
        {
            NDocumentFiles::AddText(*this->reader, names[index], this->texts[index]);
        }
        return std::move(this->reader);
    }

private:
    enum class NTarget
    {
        // These three are the numbers of the texts.
        TEXT = 0,
        HEADER = 1,
        COMMENT = 2,
        SKIPPED,
        FONTS,
        PICTURE,
        OBJECT
    };
    enum class NPictureKind
    {
        UNKNOWN,
        PNG,
        JPEG,
        EMF,
        WMF,
        PICT,
        BITMAP
    };
    // What a group in braces changes until it ends
    struct NGroup
    {
        NTarget target = NTarget::TEXT;
        bool isBlocked = false; // Pictures inside are there a second time.
        unsigned page = 0;      // of the font, or 0 for the one of the document
        int fallbackSize = 1;   // letters after a Unicode letter, for programs that do not know it
    };
    struct NPicture
    {
        NPictureKind kind = NPictureKind::UNKNOWN;
        int width = 0; // in twips
        int height = 0;
    };

    void ReadNext()
    {
        const char letter = this->data.at(this->position);
        this->position++;
        switch(letter)
        {
        case '{':
            StartGroup();
            break;
        case '}':
            EndGroup();
            break;
        case '\\':
            ReadControl();
            break;
        case '\r':
        case '\n':
        case '\0':
            break;
        default:
            AddByte(letter);
            break;
        }
    }

    void StartGroup()
    {
        constexpr size_t MAX_DEPTH = 10000;
        if(this->outer.size() > MAX_DEPTH)
        {
            ThrowDamaged();
        }
        FinishText();
        this->outer.push_back(this->group);
        this->skipped = 0;
    }

    void EndGroup()
    {
        FinishText();
        this->skipped = 0;
        if(this->outer.empty())
        {
            return;
        }
        const NTarget target = this->group.target;
        this->group = this->outer.back();
        this->outer.pop_back();
        if(target == this->group.target)
        {
            return;
        }
        if(target == NTarget::PICTURE)
        {
            AddPicture();
        }
        else if(target == NTarget::OBJECT)
        {
            AddObject();
        }
        if(target == NTarget::PICTURE || target == NTarget::OBJECT)
        {
            this->binary.clear();
            this->hasHalf = false;
        }
    }

    // One letter of the document, in the code page of the font
    void AddByte(char letter)
    {
        if(this->skipped > 0)
        {
            this->skipped--;
            return;
        }
        if(this->group.target == NTarget::PICTURE || this->group.target == NTarget::OBJECT)
        {
            AddHalf(letter);
        }
        else if(IsText())
        {
            this->bytes += letter;
        }
    }

    void AddHalf(char letter)
    {
        const int digit = GetDigit(letter);
        if(digit < 0)
        {
            return;
        }
        if(this->hasHalf)
        {
            this->binary.back() = static_cast<char>(static_cast<quint8>(this->binary.back()) | digit);
        }
        else
        {
            this->binary += static_cast<char>(digit << 4);
        }
        this->hasHalf = !this->hasHalf;
    }

    [[nodiscard]] static int GetDigit(char letter)
    {
        const int digit = letter >= '0' && letter <= '9' ? letter - '0' : letter >= 'a' && letter <= 'f' ? letter - 'a' + 10
                                                                      : letter >= 'A' && letter <= 'F'   ? letter - 'A' + 10
                                                                                                         : -1;
        return digit;
    }

    [[nodiscard]] bool IsText() const
    {
        return this->group.target == NTarget::TEXT || this->group.target == NTarget::HEADER || this->group.target == NTarget::COMMENT;
    }

    void FinishText()
    {
        if(this->bytes.isEmpty())
        {
            return;
        }
        const QString text = NDocumentFiles::DecodePage(this->bytes, this->group.page == 0 ? this->documentPage : this->group.page);
        this->bytes.clear();
        AddText(text);
    }

    void AddText(const QString& text)
    {
        FinishText();
        if(IsText())
        {
            this->texts[static_cast<size_t>(this->group.target)] += text;
        }
    }

    void ReadControl()
    {
        constexpr qsizetype MAX_NUMBER_SIZE = 11;
        if(this->position >= this->data.size())
        {
            return;
        }
        const char first = this->data.at(this->position);
        const auto isLetter = [](char letter)
        {
            return (letter >= 'a' && letter <= 'z') || (letter >= 'A' && letter <= 'Z');
        };
        if(!isLetter(first))
        {
            this->position++;
            UseSymbol(first);
            return;
        }
        const qsizetype start = this->position;
        while(this->position < this->data.size() && isLetter(this->data.at(this->position)))
        {
            this->position++;
        }
        const QByteArray word = this->data.sliced(start, this->position - start);
        const qsizetype numberStart = this->position;
        if(this->position < this->data.size() && this->data.at(this->position) == '-')
        {
            this->position++;
        }
        while(this->position < this->data.size() && this->position - numberStart < MAX_NUMBER_SIZE && this->data.at(this->position) >= '0' && this->data.at(this->position) <= '9')
        {
            this->position++;
        }
        bool hasNumber = false;
        const int number = this->data.sliced(numberStart, this->position - numberStart).toInt(&hasNumber);
        if(this->position < this->data.size() && this->data.at(this->position) == ' ')
        {
            this->position++;
        }
        UseWord(word, hasNumber ? std::optional(number) : std::nullopt);
    }

    void UseSymbol(char symbol)
    {
        constexpr qsizetype HEX_SIZE = 2;
        switch(symbol)
        {
        case '\'':
        {
            const QByteArray code = QByteArray::fromHex(this->data.mid(this->position, HEX_SIZE));
            this->position = std::min(this->position + HEX_SIZE, this->data.size());
            const bool isCounted = this->skipped > 0;
            this->skipped -= isCounted ? 1 : 0;
            if(!isCounted && IsText() && !code.isEmpty())
            {
                this->bytes += code;
            }
            break;
        }
        case '*':
            this->isOptional = true;
            break;
        case '~':
            AddText(QStringLiteral(" "));
            break;
        case '_':
            AddText(QStringLiteral("-"));
            break;
        case '\r':
        case '\n':
            AddText(QStringLiteral("\n"));
            break;
        case '\\':
        case '{':
        case '}':
            AddByte(symbol);
            break;
        default:
            break;
        }
    }

    void UseWord(const QByteArray& word, std::optional<int> number)
    {
        struct NText
        {
            QByteArrayView word;
            char16_t letter;
        };
        static constexpr std::array TEXTS{ NText{ "par", u'\n' }, NText{ "line", u'\n' }, NText{ "sect", u'\n' }, NText{ "page", u'\n' }, NText{ "row", u'\n' }, NText{ "nestrow", u'\n' }, NText{ "tab", u'\t' }, NText{ "cell", u'\t' }, NText{ "nestcell", u'\t' }, NText{ "emdash", u'\u2014' }, NText{ "endash", u'\u2013' }, NText{ "bullet", u'\u2022' }, NText{ "lquote", u'\u2018' }, NText{ "rquote", u'\u2019' }, NText{ "ldblquote", u'\u201C' }, NText{ "rdblquote", u'\u201D' }, NText{ "emspace", u' ' }, NText{ "enspace", u' ' }, NText{ "qmspace", u' ' } };
        const bool wasOptional = std::exchange(this->isOptional, false);
        const auto text = std::ranges::find(TEXTS, word, &NText::word);
        if(this->skipped > 0 && word != "bin")
        {
            this->skipped--;
            return;
        }
        if(text != TEXTS.end())
        {
            AddText(QString(QChar(text->letter)));
        }
        else if(word == "u" && number)
        {
            AddText(QString(QChar(static_cast<char16_t>(*number))));
            this->skipped = this->group.fallbackSize;
        }
        else if(word == "uc")
        {
            this->group.fallbackSize = std::max(0, number.value_or(1));
        }
        else if(word == "bin")
        {
            const qsizetype size = std::clamp<qsizetype>(number.value_or(0), 0, this->data.size() - this->position);
            if(this->group.target == NTarget::PICTURE || this->group.target == NTarget::OBJECT)
            {
                this->binary += this->data.sliced(this->position, size);
            }
            this->position += size;
        }
        else if(!UseTarget(word, wasOptional))
        {
            UseProperty(word, number);
        }
    }

    // Words that say what the group is about. Returns false for other words.
    [[nodiscard]] bool UseTarget(const QByteArray& word, bool isOptional)
    {
        struct NWord
        {
            QByteArrayView word;
            NTarget target;
        };
        static constexpr std::array WORDS{
            NWord{ "fonttbl", NTarget::FONTS }, NWord{ "colortbl", NTarget::SKIPPED }, NWord{ "stylesheet", NTarget::SKIPPED }, NWord{ "info", NTarget::SKIPPED }, NWord{ "fldinst", NTarget::SKIPPED }, NWord{ "nonshppict", NTarget::SKIPPED },
            NWord{ "sn", NTarget::SKIPPED }, NWord{ "sv", NTarget::SKIPPED }, NWord{ "nonesttables", NTarget::SKIPPED }, NWord{ "filetbl", NTarget::SKIPPED }, NWord{ "listtable", NTarget::SKIPPED }, NWord{ "listoverridetable", NTarget::SKIPPED },
            NWord{ "header", NTarget::HEADER }, NWord{ "headerl", NTarget::HEADER }, NWord{ "headerr", NTarget::HEADER }, NWord{ "headerf", NTarget::HEADER }, NWord{ "footer", NTarget::HEADER }, NWord{ "footerl", NTarget::HEADER }, NWord{ "footerr", NTarget::HEADER }, NWord{ "footerf", NTarget::HEADER },
            NWord{ "annotation", NTarget::COMMENT }, NWord{ "pict", NTarget::PICTURE }, NWord{ "objdata", NTarget::OBJECT }
        };
        static constexpr std::array<QByteArrayView, 4> TRANSPARENT_WORDS{ "shppict", "nesttableprops", "shpinst", "footnote" }; // The text inside belongs to the document.
        const bool isTransparent = std::ranges::find(TRANSPARENT_WORDS, word) != TRANSPARENT_WORDS.end();
        const auto found = std::ranges::find(WORDS, word, &NWord::word);
        if(isTransparent || (found == WORDS.end() && !isOptional))
        {
            return isTransparent;
        }
        FinishText();
        const NTarget target = found == WORDS.end() ? NTarget::SKIPPED : found->target;
        const bool isData = target == NTarget::PICTURE || target == NTarget::OBJECT;
        this->group.isBlocked = this->group.isBlocked || word == "nonshppict";
        if(isData && !this->group.isBlocked)
        {
            this->group.target = target;
            this->picture = {};
            this->binary.clear();
            this->hasHalf = false;
        }
        else if(this->group.target != NTarget::SKIPPED)
        {
            this->group.target = isData ? NTarget::SKIPPED : target;
        }
        return true;
    }

    void UseProperty(const QByteArray& word, std::optional<int> number)
    {
        struct NKind
        {
            QByteArrayView word;
            NPictureKind kind;
        };
        static constexpr std::array KINDS{ NKind{ "pngblip", NPictureKind::PNG }, NKind{ "jpegblip", NPictureKind::JPEG }, NKind{ "emfblip", NPictureKind::EMF }, NKind{ "wmetafile", NPictureKind::WMF }, NKind{ "macpict", NPictureKind::PICT }, NKind{ "dibitmap", NPictureKind::BITMAP } };
        const auto kind = std::ranges::find(KINDS, word, &NKind::word);
        if(kind != KINDS.end())
        {
            this->picture.kind = kind->kind;
        }
        else if(word == "picwgoal")
        {
            this->picture.width = number.value_or(0);
        }
        else if(word == "pichgoal")
        {
            this->picture.height = number.value_or(0);
        }
        else if(word == "ansicpg")
        {
            this->documentPage = static_cast<unsigned>(std::max(0, number.value_or(0)));
        }
        else if(word == "f" && number)
        {
            FinishText();
            this->font = *number;
            const auto known = this->fontPages.find(this->font);
            this->group.page = known == this->fontPages.end() ? 0 : known->second;
        }
        else if(this->group.target == NTarget::FONTS && number && (word == "fcharset" || word == "cpg"))
        {
            this->fontPages[this->font] = word == "cpg" ? static_cast<unsigned>(std::max(0, *number)) : GetFontPage(*number);
        }
        else if(word == "plain")
        {
            FinishText();
            this->group.page = 0;
        }
    }

    void AddPicture()
    {
        constexpr qint32 EMU_PER_TWIP = 635;
        constexpr int MAX_SIZE = 1'000'000;
        constexpr qsizetype PICT_HEADER_SIZE = 512;
        if(this->picture.kind == NPictureKind::UNKNOWN || this->binary.isEmpty())
        {
            return;
        }
        QString suffix;
        QByteArray content = this->binary;
        switch(this->picture.kind)
        {
        case NPictureKind::PNG:
            suffix = QStringLiteral("png");
            break;
        case NPictureKind::JPEG:
            suffix = QStringLiteral("jpg");
            break;
        case NPictureKind::EMF:
            suffix = QStringLiteral("emf");
            break;
        case NPictureKind::WMF:
            suffix = QStringLiteral("wmf");
            content = NOfficeArt::MakeMetafile(content, std::clamp(this->picture.width, 0, MAX_SIZE) * EMU_PER_TWIP, std::clamp(this->picture.height, 0, MAX_SIZE) * EMU_PER_TWIP);
            break;
        case NPictureKind::PICT:
            suffix = QStringLiteral("pict");
            content = QByteArray(PICT_HEADER_SIZE, '\0') + content;
            break;
        default:
            suffix = QStringLiteral("bmp");
            content = NOfficeArt::MakeBitmap(content);
            break;
        }
        this->pictureCount++;
        NGamePack::AddText(*this->reader, QStringLiteral("images/image-%1.").arg(this->pictureCount) + suffix, content);
    }

    void AddObject()
    {
        constexpr quint32 EMBEDDED = 2;
        this->objectCount++;
        const QString folder = QStringLiteral("attachments/");
        const QString name = QStringLiteral("object-%1").arg(this->objectCount);
        try
        {
            NByteParser parser(this->binary);
            parser.Skip(sizeof(quint32));
            if(parser.ReadLe32() != EMBEDDED)
            {
                return; // only a link
            }
            for(int text = 0; text < 3; text++) // the program, the topic, and the item
            {
                parser.Skip(parser.ReadLe32());
            }
            const QByteArray content = parser.ReadBytes(parser.ReadLe32());
            const NFileReaderPtr object = NDocumentFiles::Wrap(this->file, content);
            if(NCompoundParser::IsMatch(*object))
            {
                NOfficeFiles::AddCompound(*this->reader, object, folder + name + QLatin1Char('/'), 1);
            }
            else
            {
                NOfficeFiles::AddAttachment(*this->reader, content, folder, name);
            }
        }
        catch(const NArchiveError& error)
        {
            if(error.GetKind() == NArchiveErrorKind::READ_FAILED || error.GetKind() == NArchiveErrorKind::CANCELED)
            {
                throw;
            }
            this->reader->SetListError(error);
        }
    }

    NFileReaderPtr file;
    QByteArray data;
    qsizetype position = 0;
    std::unique_ptr<NPackedReader> reader = std::make_unique<NPackedReader>();
    NGroup group;
    std::vector<NGroup> outer;
    std::array<QString, 3> texts;
    QByteArray bytes; // letters that are not decoded yet
    int skipped = 0;  // letters that still have to be left out
    bool isOptional = false;
    unsigned documentPage = NNameDecoder::WESTERN;
    int font = 0;
    std::map<int, unsigned> fontPages;
    NPicture picture;
    QByteArray binary; // of a picture or an object
    bool hasHalf = false;
    int pictureCount = 0;
    int objectCount = 0;
};

}

QStringList NRtfFormat::GetSuffixes() const
{
    return { QStringLiteral("rtf") };
}

bool NRtfFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = file.Peek(0, static_cast<size_t>(MAGIC.size())) == MAGIC;
    return isMatch;
}

NArchiveReaderPtr NRtfFormat::Open(const NFileReaderPtr& file) const
{
    NArchiveReaderPtr reader = NRtfParser(file).Parse();
    return reader;
}

}
