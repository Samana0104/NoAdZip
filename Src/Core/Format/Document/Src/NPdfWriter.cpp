#include "NPdfWriter.h"

#include <QCollator>

#include "NArchiveError.h"
#include "NFilePacker.h"
#include "NPdfPicture.h"
#include "NZlibEncoder.h"

namespace NoAdZip
{

namespace
{

constexpr QLatin1StringView PICTURES("pictures");
constexpr QLatin1StringView TITLE("title");
constexpr QLatin1StringView ATTACHED_FOLDER("attachments/"); // where our reader puts them

// Text that can have any letters
QByteArray GetText(const QString& text)
{
    QByteArray all = "<FEFF";
    for(const QChar letter : text)
    {
        all += QByteArray::number(letter.unicode(), 16).rightJustified(4, '0');
    }
    all += '>';
    return all;
}

// Our reader gives the alpha channel of some pictures as a file of its own.
bool IsMask(const QString& path)
{
    const bool isMask = path.startsWith(QStringLiteral("images/")) && path.endsWith(QStringLiteral("-mask.png"));
    return isMask;
}

class NPdfBuilder final
{
public:
    NPdfBuilder(const NPackJob& job, const NPackInput& input, NFileWriter& out)
        : job(job)
        , input(input)
        , out(out)
    {
    }

    void Write()
    {
        Add("%PDF-1.7\n%\xE2\xE3\xCF\xD3\n");
        SortFiles();
        for(const NPackItem& picture : this->pictures)
        {
            WritePage(picture);
        }
        if(this->pages.isEmpty())
        {
            WriteEmptyPage();
        }
        WriteAttachments();
        WriteLists();
        WriteTable();
    }

private:
    static constexpr quint32 ROOT = 1;
    static constexpr quint32 PAGES = 2;
    static constexpr quint32 INFO = 3;
    static constexpr quint32 FIRST_FREE = 4;

    void SortFiles()
    {
        for(const NPackItem& file : this->job.GetFiles(PICTURES))
        {
            const bool isPicture = !file.path.startsWith(ATTACHED_FOLDER);
            if(!IsMask(file.path))
            {
                (isPicture ? this->pictures : this->attached).push_back(file);
            }
        }
        this->attached += this->job.GetFiles();
        // Page 10 comes after page 9.
        QCollator collator{ QLocale(QLocale::English) }; // The C locale ignores the numeric mode.
        collator.setNumericMode(true);
        std::ranges::stable_sort(this->pictures, [&collator](const NPackItem& left, const NPackItem& right)
                                 {
                                     return collator.compare(left.path, right.path) < 0;
                                 });
    }

    void Add(const QByteArray& text)
    {
        this->out.Write(reinterpret_cast<const quint8*>(text.constData()), static_cast<size_t>(text.size()));
    }

    [[nodiscard]] static QByteArray Link(quint32 number)
    {
        return QByteArray::number(number) + " 0 R";
    }

    void Begin(quint32 number)
    {
        this->places.resize(std::max<size_t>(this->places.size(), number + size_t{ 1 }));
        this->places[number] = this->out.GetPos();
        Add(QByteArray::number(number) + " 0 obj\n");
    }

    void AddObject(quint32 number, const QByteArray& value)
    {
        Begin(number);
        Add(value + "\nendobj\n");
    }

    void AddStream(quint32 number, const QByteArray& entries, const QByteArray& data)
    {
        Begin(number);
        Add("<<" + entries + " /Length " + QByteArray::number(data.size()) + ">>\nstream\n");
        Add(data);
        Add("\nendstream\nendobj\n");
    }

    // Pictures that a PDF file cannot show are attached.
    void WritePage(const NPackItem& item)
    {
        constexpr double MAX_PAGE = 14400; // what programs accept, in 1/72 inch
        constexpr unsigned QUARTER = 90;
        const QByteArray file = this->input.Read(item);
        const std::optional<NPdfPicture> picture = NPdfPicture::Read(file);
        if(!picture)
        {
            this->attached.push_back(item);
            return;
        }
        const quint32 page = this->next++;
        const quint32 image = this->next++;
        const quint32 content = this->next++;
        const quint32 mask = picture->mask.isEmpty() ? 0 : this->next++;
        const QByteArray size = "/Type /XObject /Subtype /Image /Width " + QByteArray::number(picture->width) + " /Height " + QByteArray::number(picture->height) + ' ';
        AddStream(image, size + picture->entries + (mask == 0 ? QByteArray() : " /SMask " + Link(mask)), picture->data);
        if(mask != 0)
        {
            AddStream(mask, size + "/Filter /FlateDecode /BitsPerComponent 8 /ColorSpace /DeviceGray", picture->mask);
        }
        const double fullWidth = picture->width * picture->pointsX;
        const double fullHeight = picture->height * picture->pointsY;
        const double scale = std::min(1.0, MAX_PAGE / std::max(fullWidth, fullHeight));
        const QByteArray width = QByteArray::number(fullWidth * scale, 'f', 2);
        const QByteArray height = QByteArray::number(fullHeight * scale, 'f', 2);
        AddStream(content, {}, "q " + width + " 0 0 " + height + " 0 0 cm /Picture Do Q");
        const QByteArray turn = picture->angle % QUARTER == 0 && picture->angle != 0 ? " /Rotate " + QByteArray::number(picture->angle) : QByteArray();
        AddPage(page, width + ' ' + height, turn + " /Contents " + Link(content) + " /Resources <</XObject <</Picture " + Link(image) + ">>>>");
    }

    void AddPage(quint32 number, const QByteArray& size, const QByteArray& entries)
    {
        AddObject(number, "<</Type /Page /Parent " + Link(PAGES) + " /MediaBox [0 0 " + size + ']' + entries + ">>");
        this->pages += Link(number) + '\n';
        this->pageCount++;
    }

    // Programs do not open a file without pages.
    void WriteEmptyPage()
    {
        const quint32 page = this->next++;
        AddPage(page, "595 842", " /Resources <<>>"); // A4
    }

    void WriteAttachments()
    {
        NFilePacker packer(this->input, this->out);
        for(const NPackItem& item : this->attached)
        {
            const quint32 data = this->next++;
            const quint32 size = this->next++;
            const quint32 name = this->next++;
            NFilePacker::NFile file;
            file.makeEncoder = [this]
            {
                return std::make_unique<NZlibEncoder>(this->job.level);
            };
            file.begin = [this, &item, data, size](const bool isPacked)
            {
                Begin(data);
                const QByteArray time = item.modified.isValid() ? " /ModDate (D:" + item.modified.toUTC().toString(QStringLiteral("yyyyMMddHHmmss")).toLatin1() + "Z)" : QByteArray();
                Add("<</Type /EmbeddedFile /Params <</Size " + QByteArray::number(NPackInput::GetSize(item)) + time + ">> /Length " + Link(size) + (isPacked ? " /Filter /FlateDecode" : "") + ">>\nstream\n");
            };
            file.end = [this, &item, data, size, name](const NFilePacker::NPlace& place)
            {
                Add("\nendstream\nendobj\n");
                AddObject(size, QByteArray::number(place.size));
                const QString path = item.path.startsWith(ATTACHED_FOLDER) ? item.path.sliced(ATTACHED_FOLDER.size()) : item.path;
                const QByteArray text = GetText(path);
                AddObject(name, "<</Type /Filespec /F " + text + " /UF " + text + " /EF <</F " + Link(data) + " /UF " + Link(data) + ">>>>");
                this->names.emplace_back(text, Link(name));
            };
            packer.Add(item, std::move(file));
        }
        packer.Finish();
    }

    void WriteLists()
    {
        QByteArray root = "<</Type /Catalog /Pages " + Link(PAGES);
        if(!this->names.empty())
        {
            std::ranges::sort(this->names);
            root += this->pictures.isEmpty() ? " /PageMode /UseAttachments" : "";
            root += " /Names <</EmbeddedFiles <</Names [";
            for(const auto& [name, link] : this->names)
            {
                root += name + ' ' + link + '\n';
            }
            root += "]>>>>";
        }
        AddObject(ROOT, root + ">>");
        AddObject(PAGES, "<</Type /Pages /Count " + QByteArray::number(this->pageCount) + " /Kids [" + this->pages + "]>>");
        const QString title = this->job.values.value(TITLE).trimmed();
        AddObject(INFO, "<</Producer (NoAdZip)" + (title.isEmpty() ? QByteArray() : " /Title " + GetText(title)) + ">>");
    }

    void WriteTable()
    {
        constexpr int PLACE_DIGITS = 10;
        constexpr quint64 MAX_PLACE = 9'999'999'999;
        const quint64 start = this->out.GetPos();
        if(start > MAX_PLACE)
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
        QByteArray table = "xref\n0 " + QByteArray::number(this->places.size()) + "\n0000000000 65535 f \n";
        for(const quint64 place : std::span(this->places).subspan(1))
        {
            table += QByteArray::number(place).rightJustified(PLACE_DIGITS, '0') + " 00000 n \n";
        }
        table += "trailer\n<</Size " + QByteArray::number(this->places.size()) + " /Root " + Link(ROOT) + " /Info " + Link(INFO) + ">>\nstartxref\n" + QByteArray::number(start) + "\n%%EOF\n";
        Add(table);
    }

    const NPackJob& job;
    const NPackInput& input;
    NFileWriter& out;
    QList<NPackItem> pictures;
    QList<NPackItem> attached;
    std::vector<quint64> places; // of the objects
    std::vector<std::pair<QByteArray, QByteArray>> names;
    QByteArray pages;
    int pageCount = 0;
    quint32 next = FIRST_FREE;
};

}

QStringList NPdfWriter::GetSuffixes() const
{
    return { QStringLiteral("pdf") };
}

QList<NPackSlot> NPdfWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    NPackSlot pictures;
    pictures.key = PICTURES;
    pictures.patterns = QStringList{ QStringLiteral("*.jpg"), QStringLiteral("*.jpeg"), QStringLiteral("*.jp2"), QStringLiteral("*.png") };
    NPackSlot title;
    title.key = TITLE;
    title.kind = NSlotKind::ONE_TEXT;
    NPackSlot files;
    files.key = NPackSlot::MAIN;
    return { pictures, title, files };
}

bool NPdfWriter::IsFolderRoot([[maybe_unused]] const QString& suffix) const
{
    return true;
}

void NPdfWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    NPdfBuilder(job, input, out).Write();
}

}
