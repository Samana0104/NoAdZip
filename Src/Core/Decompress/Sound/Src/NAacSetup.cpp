#include "NAacSetup.h"

#include "NAacTables.h"
#include "NArchiveError.h"
#include "NSoundSpeakers.h"

namespace NoAdZip
{

namespace
{

// Returns the index in the table of rates. Rates that are not in it use the bands of the closest one.
[[nodiscard]] quint8 ReadRate(NBitSpan& bits)
{
    constexpr quint32 OTHER = 15;
    const quint32 index = bits.Read(4);
    if(index != OTHER)
    {
        if(index >= NAacTables::RATE_COUNT)
        {
            ThrowDamaged();
        }
        return static_cast<quint8>(index);
    }
    const quint32 rate = bits.Read(24);
    const auto found = std::ranges::find(NAacTables::RATES, rate);
    if(found == NAacTables::RATES.end())
    {
        ThrowUnsupported(QStringLiteral("AAC: %1 Hz").arg(rate));
    }
    return static_cast<quint8>(found - NAacTables::RATES.begin());
}

[[nodiscard]] quint8 ReadProfile(NBitSpan& bits)
{
    constexpr quint32 MORE = 31;
    const quint32 profile = bits.Read(5);
    return static_cast<quint8>(profile == MORE ? MORE + 1 + bits.Read(6) : profile);
}

[[nodiscard]] QString GetProfileName(const quint8 profile)
{
    struct NName
    {
        quint8 profile;
        QLatin1StringView name;
    };
    constexpr std::array NAMES{
        NName{ 3, QLatin1StringView("AAC SSR") },
        NName{ 17, QLatin1StringView("AAC ER") },
        NName{ 23, QLatin1StringView("AAC LD") },
        NName{ 36, QLatin1StringView("MPEG-4 ALS") },
        NName{ 37, QLatin1StringView("MPEG-4 SLS") },
        NName{ 39, QLatin1StringView("AAC ELD") },
        NName{ 42, QLatin1StringView("xHE-AAC") },
    };
    const auto known = std::ranges::find(NAMES, profile, &NName::profile);
    const QString name = known == NAMES.end() ? QStringLiteral("AAC %1").arg(profile) : QString(known->name);
    return name;
}

}

NAacSetup NAacSetup::Read(std::span<const quint8> data)
{
    NBitSpan bits(data);
    NAacSetup setup;
    setup.profile = ReadProfile(bits);
    setup.rateIndex = ReadRate(bits);
    const quint32 layout = bits.Read(4);
    if(setup.profile == REPLICATION || setup.profile == STEREO_PARTS)
    {
        setup.keepsRate = ReadRate(bits) == setup.rateIndex;
        setup.profile = ReadProfile(bits);
    }
    if(setup.profile != LOW && setup.profile != MAIN && setup.profile != LONG_PREDICTION)
    {
        ThrowUnsupported(GetProfileName(setup.profile));
    }
    const bool isSmall = bits.ReadFlag(); // 960 samples in a packet, which only radio uses
    if(isSmall)
    {
        ThrowUnsupported(QStringLiteral("AAC 960"));
    }
    constexpr size_t DELAY_BITS = 14;
    bits.Skip(bits.ReadFlag() ? DELAY_BITS : 0);
    bits.Skip(1);
    if(layout == 0)
    {
        setup.ReadLayout(bits);
    }
    else
    {
        setup.SetLayout(layout);
    }
    // Newer files say here that the packets have more, so that old decoders do not stop at the profile.
    constexpr quint32 MORE = 0x2B7;
    constexpr unsigned MORE_BITS = 11;
    if(bits.Peek(MORE_BITS) == MORE)
    {
        bits.Skip(MORE_BITS);
        if(ReadProfile(bits) == REPLICATION && bits.ReadFlag())
        {
            setup.keepsRate = ReadRate(bits) == setup.rateIndex;
        }
    }
    return setup;
}

quint32 NAacSetup::GetRate() const
{
    return NAacTables::RATES[this->rateIndex];
}

void NAacSetup::SetLayout(unsigned number)
{
    using NSpeakers = NSoundSpeakers;
    // The standard has other places for number 7, but almost all files mean the same as with number 12.
    static const std::array<std::vector<NPart>, 13> LAYOUTS{ {
        {},
        { { SINGLE, { NSpeakers::FRONT_CENTER } } },
        { { PAIR, { NSpeakers::FRONT_LEFT, NSpeakers::FRONT_RIGHT } } },
        { { SINGLE, { NSpeakers::FRONT_CENTER } }, { PAIR, { NSpeakers::FRONT_LEFT, NSpeakers::FRONT_RIGHT } } },
        { { SINGLE, { NSpeakers::FRONT_CENTER } }, { PAIR, { NSpeakers::FRONT_LEFT, NSpeakers::FRONT_RIGHT } }, { SINGLE, { NSpeakers::BACK_CENTER } } },
        { { SINGLE, { NSpeakers::FRONT_CENTER } }, { PAIR, { NSpeakers::FRONT_LEFT, NSpeakers::FRONT_RIGHT } }, { PAIR, { NSpeakers::BACK_LEFT, NSpeakers::BACK_RIGHT } } },
        { { SINGLE, { NSpeakers::FRONT_CENTER } }, { PAIR, { NSpeakers::FRONT_LEFT, NSpeakers::FRONT_RIGHT } }, { PAIR, { NSpeakers::BACK_LEFT, NSpeakers::BACK_RIGHT } }, { DEEP, { NSpeakers::DEEP } } },
        { { SINGLE, { NSpeakers::FRONT_CENTER } }, { PAIR, { NSpeakers::FRONT_LEFT, NSpeakers::FRONT_RIGHT } }, { PAIR, { NSpeakers::SIDE_LEFT, NSpeakers::SIDE_RIGHT } }, { PAIR, { NSpeakers::BACK_LEFT, NSpeakers::BACK_RIGHT } }, { DEEP, { NSpeakers::DEEP } } },
        {},
        {},
        {},
        { { SINGLE, { NSpeakers::FRONT_CENTER } }, { PAIR, { NSpeakers::FRONT_LEFT, NSpeakers::FRONT_RIGHT } }, { PAIR, { NSpeakers::BACK_LEFT, NSpeakers::BACK_RIGHT } }, { SINGLE, { NSpeakers::BACK_CENTER } }, { DEEP, { NSpeakers::DEEP } } },
        { { SINGLE, { NSpeakers::FRONT_CENTER } }, { PAIR, { NSpeakers::FRONT_LEFT, NSpeakers::FRONT_RIGHT } }, { PAIR, { NSpeakers::SIDE_LEFT, NSpeakers::SIDE_RIGHT } }, { PAIR, { NSpeakers::BACK_LEFT, NSpeakers::BACK_RIGHT } }, { DEEP, { NSpeakers::DEEP } } },
    } };
    if(number >= LAYOUTS.size() || LAYOUTS[number].empty())
    {
        ThrowUnsupported(QStringLiteral("AAC layout %1").arg(number));
    }
    SetParts(LAYOUTS[number]);
}

void NAacSetup::ReadLayout(NBitSpan& bits)
{
    using NSpeakers = NSoundSpeakers;
    bits.Skip(4 + 2 + 4); // the number of the element, the profile, and the rate
    const quint32 frontCount = bits.Read(4);
    const quint32 sideCount = bits.Read(4);
    const quint32 backCount = bits.Read(4);
    const quint32 deepCount = bits.Read(2);
    const quint32 dataCount = bits.Read(3);
    const quint32 coupledCount = bits.Read(4);
    for(const size_t size : { 4, 4, 3 }) // ways to mix all channels into fewer
    {
        bits.Skip(bits.ReadFlag() ? size : 0);
    }
    std::vector<NPart> parts;
    const auto readParts = [&bits, &parts](quint32 count)
    {
        const size_t first = parts.size();
        for(quint32 index = 0; index < count; index++)
        {
            NPart part;
            part.element = bits.ReadFlag() ? PAIR : SINGLE;
            part.number = static_cast<quint8>(bits.Read(4));
            part.hasNumber = true;
            parts.push_back(part);
        }
        return std::span(parts).subspan(first);
    };
    const auto setSpeakers = [](std::span<NPart> found, NSpeakers::NSpeaker single, std::initializer_list<std::array<quint32, 2>> pairs)
    {
        // The last pair of the list is the usual one. With more of them, the first ones are closer to the middle.
        const size_t count = static_cast<size_t>(std::ranges::count(found, PAIR, &NPart::element));
        size_t pair = pairs.size() - std::min(pairs.size(), count);
        for(NPart& part : found)
        {
            if(part.element == SINGLE)
            {
                part.speakers = { single };
            }
            else if(pair < pairs.size())
            {
                part.speakers = *(pairs.begin() + pair++);
            }
        }
    };
    setSpeakers(readParts(frontCount), NSpeakers::FRONT_CENTER, { { NSpeakers::FRONT_LEFT_CENTER, NSpeakers::FRONT_RIGHT_CENTER }, { NSpeakers::FRONT_LEFT, NSpeakers::FRONT_RIGHT } });
    setSpeakers(readParts(sideCount), NSpeakers::BACK_CENTER, { { NSpeakers::SIDE_LEFT, NSpeakers::SIDE_RIGHT } });
    setSpeakers(readParts(backCount), NSpeakers::BACK_CENTER, { { NSpeakers::BACK_LEFT, NSpeakers::BACK_RIGHT } });
    for(quint32 index = 0; index < deepCount; index++)
    {
        parts.push_back({ DEEP, { NSpeakers::DEEP }, static_cast<quint8>(bits.Read(4)), true });
    }
    bits.Skip(dataCount * size_t{ 4 } + coupledCount * size_t{ 5 });
    bits.SetPos((bits.GetPos() + 7) / 8 * 8);
    bits.Skip(size_t{ bits.Read(8) } * 8); // a comment
    if(parts.empty() || bits.IsPastEnd())
    {
        ThrowDamaged();
    }
    SetParts(parts);
}

void NAacSetup::SetParts(std::span<const NPart> parts)
{
    this->places.clear();
    this->channelCount = 0;
    this->speakers = 0;
    bool isKnown = true;
    for(const NPart& part : parts)
    {
        for(size_t channel = 0; channel < (part.element == PAIR ? 2U : 1U); channel++)
        {
            const quint32 speaker = part.speakers[channel];
            isKnown = isKnown && speaker != 0 && (this->speakers & speaker) == 0;
            this->speakers |= speaker;
            this->channelCount++;
        }
    }
    this->speakers = isKnown ? this->speakers : 0;
    quint8 next = 0;
    for(const NPart& part : parts)
    {
        NPlace place{ part.element, part.number, part.hasNumber, {} };
        for(size_t channel = 0; channel < (part.element == PAIR ? 2U : 1U); channel++)
        {
            place.channels[channel] = isKnown ? static_cast<quint8>(std::popcount(this->speakers & (part.speakers[channel] - 1))) : next++;
        }
        this->places.push_back(place);
    }
}

}
