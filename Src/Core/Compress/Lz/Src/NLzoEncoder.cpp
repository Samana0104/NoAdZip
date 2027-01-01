#include "NLzoEncoder.h"

#include "NLazyParser.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 WINDOW_SIZE = 0xBFFF;
constexpr quint32 MAX_MATCH = 0xFFFF;
constexpr quint32 NEAR_DISTANCE = 0x800;
constexpr quint32 MIDDLE_DISTANCE = 0x4000;
constexpr quint8 MIDDLE_CODE = 0x20;
constexpr quint8 FAR_CODE = 0x10;

class NLzoPacker final
{
public:
    explicit NLzoPacker(std::span<const quint8> data)
        : data(data)
    {
        this->out.reserve(data.size() / 2 + 16);
    }

    [[nodiscard]] std::vector<quint8> Pack(NPackLevel level)
    {
        size_t pos = 0;
        NLazyParser::Parse(
            this->data, 0, WINDOW_SIZE, MAX_MATCH, level, [&pos](size_t)
            {
                pos++;
            },
            [this, &pos](const NMatch& match)
            {
                // A short match from far away needs as much room as its bytes.
                if(match.length > NLazyParser::MIN_MATCH || match.distance <= NEAR_DISTANCE)
                {
                    AddLiterals(pos);
                    AddMatch(match);
                    this->literalStart = pos + match.length;
                }
                pos += match.length;
            });
        AddLiterals(this->data.size());
        // A match that leads nowhere is the end.
        this->out.insert(this->out.end(), { FAR_CODE | 1, 0, 0 });
        return std::move(this->out);
    }

private:
    void AddLiterals(size_t end)
    {
        constexpr size_t MAX_FIRST = 238;
        constexpr quint8 FIRST_CODE = 17;
        constexpr size_t MAX_FREE = 3; // these go into the last match
        constexpr size_t MAX_SHORT = 18;
        const size_t count = end - this->literalStart;
        if(count == 0)
        {
            return;
        }
        if(this->out.empty() && count <= MAX_FIRST)
        {
            this->out.push_back(static_cast<quint8>(FIRST_CODE + count));
        }
        else if(count <= MAX_FREE)
        {
            this->out[this->out.size() - 2] |= static_cast<quint8>(count);
        }
        else if(count <= MAX_SHORT)
        {
            this->out.push_back(static_cast<quint8>(count - MAX_FREE));
        }
        else
        {
            this->out.push_back(0);
            AddCount(count - MAX_SHORT);
        }
        const std::span<const quint8> literals = this->data.subspan(this->literalStart, count);
        this->out.insert(this->out.end(), literals.begin(), literals.end());
    }

    void AddMatch(const NMatch& match)
    {
        constexpr quint32 MAX_NEAR_LENGTH = 8;
        constexpr quint32 MAX_MIDDLE_LENGTH = 33;
        constexpr quint32 MAX_FAR_LENGTH = 9;
        constexpr quint32 FAR_BIT = 8;
        quint32 distance = match.distance;
        if(match.length <= MAX_NEAR_LENGTH && distance <= NEAR_DISTANCE)
        {
            distance--;
            this->out.push_back(static_cast<quint8>(((match.length - 1) << 5) | ((distance & 7) << 2)));
            this->out.push_back(static_cast<quint8>(distance >> 3));
            return;
        }
        quint8 code = MIDDLE_CODE;
        quint32 maxLength = MAX_MIDDLE_LENGTH;
        if(distance <= MIDDLE_DISTANCE)
        {
            distance--;
        }
        else
        {
            distance -= MIDDLE_DISTANCE;
            code = static_cast<quint8>(FAR_CODE | ((distance >> 11) & FAR_BIT));
            maxLength = MAX_FAR_LENGTH;
        }
        if(match.length <= maxLength)
        {
            this->out.push_back(static_cast<quint8>(code | (match.length - 2)));
        }
        else
        {
            this->out.push_back(code);
            AddCount(match.length - maxLength);
        }
        this->out.push_back(static_cast<quint8>(distance << 2));
        this->out.push_back(static_cast<quint8>(distance >> 6));
    }

    void AddCount(size_t count)
    {
        for(; count > 0xFF; count -= 0xFF)
        {
            this->out.push_back(0);
        }
        this->out.push_back(static_cast<quint8>(count));
    }

    std::span<const quint8> data;
    size_t literalStart = 0;
    std::vector<quint8> out;
};

}

std::vector<quint8> NLzoEncoder::PackBlock(std::span<const quint8> data, NPackLevel level)
{
    std::vector<quint8> packed = NLzoPacker(data).Pack(level);
    return packed;
}

}
