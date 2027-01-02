#include "NPdfText.h"

#include "NPdfParser.h"

namespace NoAdZip
{

namespace
{

constexpr int MAX_DEPTH = 12;           // of forms in forms
constexpr int MAX_FORMS = 20000;        // on a page
constexpr qsizetype MAX_TEXT = 1 << 26; // of a page

// Skips a picture in the middle of a page. It ends with EI, which can also be a part of the picture.
void SkipPicture(NPdfParser& parser, const QByteArray& program)
{
    constexpr qsizetype LOOK_SIZE = 12;
    qsizetype pos = parser.GetPos();
    for(pos = program.indexOf("EI", pos + 1); pos >= 0; pos = program.indexOf("EI", pos + 1))
    {
        const QByteArray after = program.mid(pos + 2, LOOK_SIZE);
        const bool isReadable = std::ranges::all_of(after, [](char letter)
                                                    {
                                                        return (letter >= ' ' && letter <= '~') || letter == '\n' || letter == '\r' || letter == '\t';
                                                    });
        if(NPdfParser::IsSpace(program[pos - 1]) && isReadable && (after.isEmpty() || NPdfParser::IsSpace(after[0])))
        {
            break;
        }
    }
    parser.Seek(pos < 0 ? program.size() : pos + 2);
}

}

NPdfMatrix NPdfMatrix::FromValues(const std::span<const NPdfValue> values)
{
    constexpr size_t COUNT = 6;
    NPdfMatrix matrix;
    if(values.size() >= COUNT)
    {
        matrix = { values[0].GetNumber(), values[1].GetNumber(), values[2].GetNumber(), values[3].GetNumber(), values[4].GetNumber(), values[5].GetNumber() };
    }
    return matrix;
}

NPdfMatrix NPdfMatrix::operator*(const NPdfMatrix& next) const
{
    return { .xToX = this->xToX * next.xToX + this->xToY * next.yToX,
             .xToY = this->xToX * next.xToY + this->xToY * next.yToY,
             .yToX = this->yToX * next.xToX + this->yToY * next.yToX,
             .yToY = this->yToX * next.xToY + this->yToY * next.yToY,
             .moveX = this->moveX * next.xToX + this->moveY * next.yToX + next.moveX,
             .moveY = this->moveX * next.xToY + this->moveY * next.yToY + next.moveY };
}

QPointF NPdfMatrix::Map(const QPointF point) const
{
    return { point.x() * this->xToX + point.y() * this->yToX + this->moveX, point.x() * this->xToY + point.y() * this->yToY + this->moveY };
}

NPdfText::NPdfText(NPdfFilePtr file)
    : file(std::move(file))
{
}

QString NPdfText::Read(const NPdfValue& page, const NPdfValue& resources)
{
    this->state = {};
    this->states.clear();
    this->text.clear();
    this->lastPiece.clear();
    this->formCount = 0;
    QByteArray program;
    const NPdfObject contents = this->file->Follow(page.Get("Contents"));
    if(contents.HasStream())
    {
        program = this->file->UnpackAll(contents);
    }
    for(const NPdfValue& part : contents.value.GetKind() == NPdfKind::LIST ? contents.value.GetItems() : std::span<const NPdfValue>())
    {
        program += this->file->UnpackAll(this->file->Follow(part)) + '\n';
    }
    Run(program, resources, 0);
    RunNotes(page);
    return std::move(this->text);
}

void NPdfText::Run(const QByteArray& program, const NPdfValue& resources, const int depth)
{
    constexpr size_t MAX_VALUES = 64;
    constexpr size_t MAX_STATES = 512;
    NPdfParser parser(program);
    const size_t firstState = this->states.size();
    std::vector<NPdfValue> values;
    for(NPdfValue value = parser.Read(false); value.GetKind() != NPdfKind::FINISH && this->text.size() < MAX_TEXT; value = parser.Read(false))
    {
        if(value.GetKind() != NPdfKind::WORD)
        {
            if(values.size() < MAX_VALUES)
            {
                values.push_back(std::move(value));
            }
            continue;
        }
        if(value.IsWord("q") && this->states.size() < MAX_STATES)
        {
            this->states.push_back(this->state);
        }
        else if(value.IsWord("Q") && this->states.size() > firstState)
        {
            this->state = this->states.back();
            this->states.pop_back();
        }
        else if(value.IsWord("cm") && values.size() >= 6)
        {
            this->state.place = NPdfMatrix::FromValues(values) * this->state.place;
        }
        else if(value.IsWord("Do") && !values.empty() && depth < MAX_DEPTH)
        {
            const NPdfValue objects = this->file->Get(resources, "XObject");
            RunForm(this->file->Follow(objects.Get(values.back().GetBytes())), resources, depth);
        }
        else if(value.IsWord("ID"))
        {
            SkipPicture(parser, program);
        }
        else
        {
            RunText(value.GetBytes(), values, resources);
        }
        values.clear();
    }
    if(this->states.size() > firstState)
    {
        this->state = this->states[firstState];
        this->states.resize(firstState);
    }
}

void NPdfText::RunText(const QByteArrayView word, const std::span<const NPdfValue> values, const NPdfValue& resources)
{
    constexpr double EM = 1000;
    constexpr double PERCENT = 100;
    const auto number = [&values](size_t index)
    {
        return index < values.size() ? values[index].GetNumber() : 0;
    };
    if(word == "BT")
    {
        this->line = {};
        this->cursor = {};
    }
    else if(word == "Tf" && values.size() >= 2)
    {
        this->state.font = GetFont(values[0], resources);
        this->state.size = number(1);
    }
    else if(word == "Tm" && values.size() >= 6)
    {
        this->line = NPdfMatrix::FromValues(values);
        this->cursor = this->line;
    }
    else if(word == "Td" || word == "TD")
    {
        this->state.leading = word == "TD" ? -number(1) : this->state.leading;
        MoveLine(number(0), number(1));
    }
    else if(word == "T*")
    {
        MoveLine(0, -this->state.leading);
    }
    else if(word == "Tc")
    {
        this->state.letterGap = number(0);
    }
    else if(word == "Tw")
    {
        this->state.wordGap = number(0);
    }
    else if(word == "Tz")
    {
        this->state.scale = number(0) / PERCENT;
    }
    else if(word == "TL")
    {
        this->state.leading = number(0);
    }
    else if(word == "Ts")
    {
        this->state.rise = number(0);
    }
    else if((word == "Tj" || word == "'") && !values.empty())
    {
        if(word == "'")
        {
            MoveLine(0, -this->state.leading);
        }
        Show(values.back().GetBytes());
    }
    else if(word == "\"" && values.size() >= 3)
    {
        this->state.wordGap = number(0);
        this->state.letterGap = number(1);
        MoveLine(0, -this->state.leading);
        Show(values[2].GetBytes());
    }
    else if(word == "TJ" && !values.empty())
    {
        for(const NPdfValue& item : values.back().GetItems())
        {
            if(item.GetKind() == NPdfKind::TEXT)
            {
                Show(item.GetBytes());
            }
            else
            {
                const double move = -item.GetNumber() / EM * this->state.size * this->state.scale;
                this->cursor = NPdfMatrix{ .moveX = move, .moveY = 0 } * this->cursor;
            }
        }
    }
}

// Notes and fields of a page have a form of their own, which is drawn on the page.
void NPdfText::RunNotes(const NPdfValue& page)
{
    constexpr qint64 HIDDEN_FLAG = 2;
    const NPdfValue notes = this->file->Get(page, "Annots");
    for(const NPdfValue& item : notes.GetItems())
    {
        const NPdfValue note = this->file->Resolve(item);
        const NPdfValue forms = this->file->Get(note, "AP");
        NPdfObject form = this->file->Follow(forms.Get("N"));
        if(!form.HasStream())
        {
            form = this->file->Follow(form.value.Get(this->file->Get(note, "AS").GetBytes())); // one for each state
        }
        if(form.HasStream() && (this->file->Get(note, "F").GetInteger() & HIDDEN_FLAG) == 0)
        {
            const NPdfValue place = this->file->ResolveAll(note.Get("Rect"));
            this->state = {};
            if(place.GetItems().size() >= 2)
            {
                this->state.place = { .moveX = place.GetItems()[0].GetNumber(), .moveY = place.GetItems()[1].GetNumber() };
            }
            RunForm(form, {}, 0);
        }
    }
}

void NPdfText::RunForm(const NPdfObject& form, const NPdfValue& resources, const int depth)
{
    this->formCount++;
    if(!form.HasStream() || form.value.Get("Subtype").IsName("Image") || this->formCount > MAX_FORMS)
    {
        return;
    }
    const NPdfValue own = this->file->Get(form.value, "Resources");
    const NPdfValue matrix = this->file->ResolveAll(form.value.Get("Matrix"));
    const NState before = this->state;
    this->state.place = NPdfMatrix::FromValues(matrix.GetItems()) * this->state.place;
    Run(this->file->UnpackAll(form), own.GetKind() == NPdfKind::MAP ? own : resources, depth + 1);
    this->state = before;
}

void NPdfText::MoveLine(const double x, const double y)
{
    this->line = NPdfMatrix{ .moveX = x, .moveY = y } * this->line;
    this->cursor = this->line;
}

void NPdfText::Show(const QByteArray& bytes)
{
    if(this->state.font == nullptr)
    {
        return;
    }
    QString piece;
    double width = 0;
    const auto add = [&]
    {
        AddPiece(piece, width);
        this->cursor = NPdfMatrix{ .moveX = width } * this->cursor;
        piece.clear();
        width = 0;
    };
    for(const NPdfGlyph& glyph : this->state.font->Decode(bytes))
    {
        const bool isGap = glyph.text.isEmpty(); // an unknown letter, which is often a space
        if(isGap != piece.isEmpty())
        {
            add();
        }
        piece += glyph.text;
        width += (glyph.width * this->state.size + this->state.letterGap + (glyph.isSpace ? this->state.wordGap : 0)) * this->state.scale;
    }
    add();
}

void NPdfText::AddPiece(const QString& piece, const double width)
{
    constexpr double NEW_LINE = 0.5; // these are parts of the height
    constexpr double NEW_WORD = 0.17;
    constexpr double SAME_PLACE = 0.1;
    if(piece.isEmpty())
    {
        return;
    }
    const NPdfMatrix place = this->cursor * this->state.place;
    const QPointF start = place.Map(QPointF(0, this->state.rise));
    const QPointF end = place.Map(QPointF(width, this->state.rise));
    const QPointF top = place.Map(QPointF(0, this->state.rise + this->state.size));
    const double height = std::hypot(top.x() - start.x(), top.y() - start.y());
    const QPointF way = start - this->lastEnd;
    const QPointF line = end - start;
    const double length = std::hypot(line.x(), line.y());
    const QPointF direction = length > 0 ? line / length : QPointF(1, 0);
    const double along = QPointF::dotProduct(way, direction);
    const double across = way.x() * direction.y() - way.y() * direction.x();
    const QPointF shift = start - this->lastStart;
    // Some programs draw the same text again next to it to make it bold.
    const bool isAgain = piece == this->lastPiece && std::hypot(shift.x(), shift.y()) < height * SAME_PLACE;
    if(!isAgain)
    {
        const bool isStart = this->text.isEmpty() || this->text.endsWith(QLatin1Char('\n'));
        if(!isStart && (std::abs(across) > height * NEW_LINE || along < -height * NEW_LINE))
        {
            this->text += QLatin1Char('\n');
        }
        else if(!isStart && along > height * NEW_WORD && !this->text.back().isSpace() && !piece.front().isSpace())
        {
            this->text += QLatin1Char(' ');
        }
        this->text += piece;
    }
    this->lastPiece = piece;
    this->lastStart = start;
    this->lastEnd = end;
}

NPdfText::NFontPtr NPdfText::GetFont(const NPdfValue& name, const NPdfValue& resources)
{
    const NPdfValue fontList = this->file->Get(resources, "Font");
    const NPdfValue& link = fontList.Get(name.GetBytes());
    const NFontPtr known = this->fonts.value(link.GetObject());
    if(known != nullptr)
    {
        return known;
    }
    const NPdfValue map = this->file->Resolve(link);
    NFontPtr font = map.GetKind() == NPdfKind::MAP ? std::make_shared<const NPdfFont>(*this->file, map) : nullptr;
    if(link.GetKind() == NPdfKind::LINK)
    {
        this->fonts.insert(link.GetObject(), font);
    }
    return font;
}

}
