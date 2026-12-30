#include "NAcePicture.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 MAX_WIDTH = 16 * 1024 * 1024;
constexpr quint32 MAX_PLANES = 1024;
constexpr int NEUTRAL = 128;

// Sorts a difference of two pixels into nine classes.
int GetClass(int difference)
{
    constexpr std::array<int, 3> LIMITS{ 2, 6, 20 };
    const int size = std::abs(difference);
    int result = 0;
    if(size > 0)
    {
        result = 1;
        for(const int limit : LIMITS)
        {
            result += size > limit ? 1 : 0;
        }
    }
    return difference < 0 ? -result : result;
}

// Bits that a difference needs
int GetCost(int difference)
{
    const int value = static_cast<qint8>(difference);
    const int width = std::bit_width(static_cast<unsigned>(value >= 0 ? 2 * value : -2 * value - 1));
    return width;
}

// How a plane follows the plane before it
int GetReference(quint32 kind, int value)
{
    constexpr int WEIGHT = 11; // of 16
    return kind == 2 ? value * WEIGHT >> 4 : value;
}

}

quint32 NAcePicture::ReadNumber(NMsbBitReader& reader, unsigned lowBits)
{
    // Golomb-Rice code
    quint32 value = reader.Read(lowBits);
    while(reader.Read(1) != 0)
    {
        value += 1U << lowBits;
        if(value > MAX_WIDTH)
        {
            ThrowDamaged();
        }
    }
    return value;
}

NAcePicture::NAcePicture(NMsbBitReader& reader)
{
    constexpr unsigned WIDTH_BITS = 12;
    constexpr unsigned PLANE_BITS = 2;
    this->width = ReadNumber(reader, WIDTH_BITS);
    this->planes = ReadNumber(reader, PLANE_BITS);
    if(this->width == 0 || this->planes == 0 || this->planes > MAX_PLANES)
    {
        ThrowDamaged();
    }
    this->previous.resize(1 + this->width + this->planes);
    this->current.resize(this->previous.size());
}

size_t NAcePicture::NPixels::GetContext() const
{
    const int context = 81 * GetClass(this->next - this->above) + 9 * GetClass(this->above - this->corner) + GetClass(this->corner - this->left);
    return static_cast<size_t>(std::abs(context));
}

int NAcePicture::NPixels::Guess(size_t predictor) const
{
    int guess = 0;
    switch(predictor)
    {
    case 0:
        guess = this->above;
        break;
    case 1:
        guess = this->left;
        break;
    case 2:
        guess = (this->above + this->left) >> 1;
        break;
    default:
        guess = static_cast<quint8>(this->above + this->left - this->corner);
        break;
    }
    return guess;
}

int NAcePicture::DecodePixel(NMsbBitReader& reader, NContext& context, const NPixels& pixels)
{
    constexpr int MAX_USE_COUNT = 128;
    constexpr int MAX_COST = 0x7F;
    context.useCount++;
    const auto average = static_cast<unsigned>(context.errorSum / context.useCount);
    const quint32 number = ReadNumber(reader, static_cast<unsigned>(std::bit_width(average)));
    const int half = static_cast<int>(number >> 1);
    const int difference = (number & 1) != 0 ? -half - 1 : half;
    const int pixel = static_cast<quint8>(pixels.Guess(context.predictor) + difference);

    context.errorSum += std::abs(difference);
    if(context.useCount == MAX_USE_COUNT)
    {
        context.useCount >>= 1;
        context.errorSum >>= 1;
    }
    context.predictor = 0;
    bool isTooLarge = false;
    for(size_t index = 0; index < PREDICTORS; index++)
    {
        context.costs[index] += GetCost(pixel - pixels.Guess(index));
        isTooLarge = isTooLarge || context.costs[index] > MAX_COST;
        if(context.costs[index] < context.costs[context.predictor])
        {
            context.predictor = index;
        }
    }
    if(isTooLarge)
    {
        for(int& cost : context.costs)
        {
            cost >>= 1;
        }
    }
    return pixel;
}

std::optional<NAceMode> NAcePicture::DecodeRow(NMsbBitReader& reader, std::vector<quint8>& out)
{
    if(reader.Read(1) == 0)
    {
        const NAceMode nextMode = NAceMode::Read(reader);
        return nextMode;
    }
    // Index 0 stands for the position before the row.
    std::ranges::fill(this->current, quint8{ 0 });
    for(size_t plane = 0; plane < this->planes; plane++)
    {
        constexpr quint32 MAX_KIND = 2;
        const quint32 kind = plane == 0 ? 0 : reader.Read(2);
        if(kind > MAX_KIND)
        {
            ThrowDamaged();
        }
        // Planes of kind 1 and 2 hold differences to the plane before.
        const auto readAbove = [this, kind](size_t column)
        {
            const int value = this->previous[column + 1];
            return kind == 0 ? value : static_cast<quint8>(NEUTRAL + value - GetReference(kind, this->previous[column]));
        };
        NModel& model = plane == 0 ? this->firstModel : this->otherModel;
        const int start = kind == 0 ? 0 : NEUTRAL;
        NPixels pixels{ start, start, readAbove(plane), start };
        for(size_t column = plane; column < this->width; column += this->planes)
        {
            pixels.corner = pixels.above;
            pixels.above = pixels.next;
            pixels.next = readAbove(column + this->planes);
            const int pixel = DecodePixel(reader, model[pixels.GetContext()], pixels);
            pixels.left = pixel;
            const int value = kind == 0 ? pixel : pixel + GetReference(kind, this->current[column]) - NEUTRAL;
            this->current[column + 1] = static_cast<quint8>(value);
        }
    }
    out.insert(out.end(), this->current.begin() + 1, this->current.begin() + 1 + static_cast<ptrdiff_t>(this->width));
    std::swap(this->previous, this->current);
    return std::nullopt;
}

}
