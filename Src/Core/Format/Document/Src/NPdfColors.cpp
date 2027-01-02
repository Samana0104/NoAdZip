#include "NPdfColors.h"

namespace NoAdZip
{

namespace
{

constexpr int MAX_DEPTH = 8;
constexpr double FULL = 255;
constexpr size_t COLOR_CHANNELS = 3;
constexpr size_t PRINT_CHANNELS = 4;

[[nodiscard]] quint8 ToByte(const double value)
{
    return static_cast<quint8>(std::lround(std::clamp(std::isfinite(value) ? value : 0, 0.0, 1.0) * FULL));
}

// Lab with the white of paper in daylight
[[nodiscard]] NPdfColors::NColor ConvertLab(const double light, const double first, const double second)
{
    const auto undo = [](double value)
    {
        constexpr double LIMIT = 6.0 / 29;
        return value > LIMIT ? value * value * value : 3 * LIMIT * LIMIT * (value - 4.0 / 29);
    };
    const auto curve = [](double value)
    {
        constexpr double LINE_END = 0.0031308;
        return value <= LINE_END ? value * 12.92 : 1.055 * std::pow(value, 1 / 2.4) - 0.055;
    };
    const double middle = (light + 16) / 116;
    const double x = 0.9505 * undo(middle + first / 500);
    const double y = undo(middle);
    const double z = 1.089 * undo(middle - second / 200);
    return { ToByte(curve(3.2406 * x - 1.5372 * y - 0.4986 * z)), ToByte(curve(-0.9689 * x + 1.8758 * y + 0.0415 * z)), ToByte(curve(0.0557 * x - 0.204 * y + 1.057 * z)) };
}

}

NPdfColors::NPdfColors(const NPdfFile& file, const NPdfValue& value, const NPdfValue& resources, const int depth)
{
    const NPdfValue space = file.Resolve(value);
    const std::span<const NPdfValue> items = space.GetItems();
    const QByteArray name = space.GetKind() == NPdfKind::NAME ? space.GetBytes() : items.empty() ? QByteArray()
                                                                                                 : file.Resolve(items.front()).GetBytes();
    if(name == "DeviceRGB" || name == "CalRGB" || name == "RGB")
    {
        this->type = NType::COLOR;
        this->channels = COLOR_CHANNELS;
    }
    else if(name == "DeviceCMYK" || name == "CMYK")
    {
        this->type = NType::PRINT;
        this->channels = PRINT_CHANNELS;
    }
    else if(items.size() >= 2 && depth < MAX_DEPTH)
    {
        Load(file, space, resources, depth);
    }
    else if(space.GetKind() == NPdfKind::NAME && name != "DeviceGray" && name != "CalGray" && name != "G" && depth < MAX_DEPTH)
    {
        const NPdfValue named = file.Get(resources, "ColorSpace").Get(name);
        if(named.GetKind() != NPdfKind::NOTHING)
        {
            *this = NPdfColors(file, named, resources, depth + 1);
        }
    }
}

void NPdfColors::Load(const NPdfFile& file, const NPdfValue& list, const NPdfValue& resources, const int depth)
{
    const std::span<const NPdfValue> items = list.GetItems();
    const QByteArray name = file.Resolve(items[0]).GetBytes();
    if(name == "ICCBased")
    {
        const qint64 count = file.Get(file.Resolve(items[1]), "N").GetInteger(1);
        this->type = count == COLOR_CHANNELS ? NType::COLOR : count == PRINT_CHANNELS ? NType::PRINT
                                                                                      : NType::GRAY;
        this->channels = this->type == NType::COLOR ? COLOR_CHANNELS : this->type == NType::PRINT ? PRINT_CHANNELS
                                                                                                  : 1;
    }
    else if(name == "Lab")
    {
        this->type = NType::LAB;
        this->channels = COLOR_CHANNELS;
        const NPdfValue range = file.ResolveAll(file.Resolve(items[1]).Get("Range"));
        for(size_t index = 0; index < std::min(range.GetItems().size(), this->labRange.size()); index++)
        {
            this->labRange[index] = range.GetItems()[index].GetNumber();
        }
    }
    else if((name == "Indexed" || name == "I") && items.size() >= 4)
    {
        constexpr qint64 MAX_COLOR = 255;
        this->type = NType::PALETTE;
        const NPdfColors colors(file, items[1], resources, depth + 1);
        const NPdfObject table = file.Follow(items[3]);
        const QByteArray bytes = table.HasStream() ? file.UnpackAll(table) : table.value.GetBytes();
        const qint64 count = std::clamp<qint64>(file.Resolve(items[2]).GetInteger(), 0, MAX_COLOR) + 1;
        std::vector<double> values(colors.GetChannels());
        for(qsizetype color = 0; color < count; color++)
        {
            for(size_t channel = 0; channel < values.size(); channel++)
            {
                const qsizetype place = color * static_cast<qsizetype>(values.size()) + static_cast<qsizetype>(channel);
                const std::pair<double, double> range = colors.GetRange(channel, 8);
                values[channel] = range.first + (place < bytes.size() ? static_cast<quint8>(bytes[place]) : 0) / FULL * (range.second - range.first);
            }
            const NColor made = colors.Convert(values);
            this->palette.append(reinterpret_cast<const char*>(made.data()), static_cast<qsizetype>(made.size()));
        }
    }
    else if((name == "Separation" || name == "DeviceN") && items.size() >= 4)
    {
        constexpr size_t MAX_INKS = 32;
        this->type = NType::INKS;
        const NPdfValue inks = file.Resolve(items[1]);
        this->channels = name == "DeviceN" ? std::clamp<size_t>(inks.GetItems().size(), 1, MAX_INKS) : 1;
        this->base = std::make_shared<const NPdfColors>(file, items[2], resources, depth + 1);
        this->function = NPdfFunction::Open(file, items[3]);
    }
    else if(name == "Pattern")
    {
        *this = NPdfColors(file, items[1], resources, depth + 1);
    }
}

NPdfColors::NType NPdfColors::GetType() const
{
    return this->type;
}

size_t NPdfColors::GetChannels() const
{
    return this->channels;
}

const QByteArray& NPdfColors::GetPalette() const
{
    return this->palette;
}

std::pair<double, double> NPdfColors::GetRange(const size_t channel, const unsigned bits) const
{
    constexpr double FULL_LIGHT = 100;
    std::pair<double, double> range{ 0, 1 };
    if(this->type == NType::PALETTE)
    {
        range.second = static_cast<double>((1U << bits) - 1);
    }
    else if(this->type == NType::LAB)
    {
        range = channel == 0 ? std::pair<double, double>{ 0, FULL_LIGHT } : std::pair<double, double>{ this->labRange[channel * 2 - 2], this->labRange[channel * 2 - 1] };
    }
    return range;
}

NPdfColors::NColor NPdfColors::Convert(const std::span<const double> channels) const
{
    NColor color{};
    switch(this->type)
    {
    case NType::GRAY:
        color.fill(ToByte(channels[0]));
        break;
    case NType::COLOR:
        color = { ToByte(channels[0]), ToByte(channels[1]), ToByte(channels[2]) };
        break;
    case NType::PRINT:
        for(size_t channel = 0; channel < color.size(); channel++)
        {
            color[channel] = ToByte((1 - std::clamp(channels[channel], 0.0, 1.0)) * (1 - std::clamp(channels[3], 0.0, 1.0)));
        }
        break;
    case NType::LAB:
        color = ConvertLab(channels[0], channels[1], channels[2]);
        break;
    case NType::PALETTE:
    {
        const qsizetype place = static_cast<qsizetype>(std::clamp(channels[0], 0.0, FULL)) * static_cast<qsizetype>(color.size());
        if(place < this->palette.size())
        {
            std::copy_n(this->palette.begin() + place, color.size(), color.begin());
        }
        break;
    }
    case NType::INKS:
    {
        std::vector<double> values = this->function != nullptr ? this->function->Run(channels) : std::vector<double>();
        if(values.size() >= this->base->GetChannels())
        {
            color = this->base->Convert(values);
        }
        else
        {
            color.fill(ToByte(1 - channels[0])); // more ink is darker
        }
        break;
    }
    }
    return color;
}

}
