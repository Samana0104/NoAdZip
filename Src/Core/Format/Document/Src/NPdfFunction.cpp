#include "NPdfFunction.h"

#include <QtEndian>

#include "NPdfParser.h"

namespace NoAdZip
{

namespace
{

constexpr int MAX_DEPTH = 8;
constexpr int MAX_STEPS = 100'000; // of one run
constexpr size_t MAX_STACK = 256;
constexpr qint64 MAX_SAMPLES = 1 << 28;

[[nodiscard]] double Scale(const double value, const double fromStart, const double fromEnd, const double toStart, const double toEnd)
{
    return fromEnd == fromStart ? toStart : toStart + (value - fromStart) * (toEnd - toStart) / (fromEnd - fromStart);
}

}

std::vector<double> NPdfFunction::ReadNumbers(const NPdfFile& file, const NPdfValue& list)
{
    std::vector<double> numbers;
    const NPdfValue items = file.Resolve(list);
    for(const NPdfValue& item : items.GetItems())
    {
        numbers.push_back(file.Resolve(item).GetNumber());
    }
    return numbers;
}

NPdfFunctionPtr NPdfFunction::Open(const NPdfFile& file, const NPdfValue& value, const int depth)
{
    constexpr qint64 BYTE_BITS = 8;
    constexpr size_t MAX_INPUTS = 8;
    const NPdfObject object = file.Follow(value);
    const qint64 number = file.Get(object.value, "FunctionType").GetInteger(-1);
    const bool isKnown = number == 0 || (number >= static_cast<qint64>(NType::CURVE) && number <= static_cast<qint64>(NType::PROGRAM));
    if(!isKnown || depth > MAX_DEPTH)
    {
        return nullptr;
    }
    const std::shared_ptr<NPdfFunction> function = std::make_shared<NPdfFunction>();
    function->type = static_cast<NType>(number);
    function->domain = ReadNumbers(file, object.value.Get("Domain"));
    function->range = ReadNumbers(file, object.value.Get("Range"));
    bool isRight = function->domain.size() >= 2;
    switch(function->type)
    {
    case NType::TABLE:
    {
        qint64 count = static_cast<qint64>(function->range.size() / 2);
        for(const double size : ReadNumbers(file, object.value.Get("Size")))
        {
            function->sizes.push_back(static_cast<qint64>(size));
            isRight = isRight && size >= 1 && count <= MAX_SAMPLES / static_cast<qint64>(size);
            count *= isRight ? static_cast<qint64>(size) : 0;
        }
        function->bits = static_cast<unsigned>(file.Get(object.value, "BitsPerSample").GetInteger(BYTE_BITS));
        function->encode = ReadNumbers(file, object.value.Get("Encode"));
        function->decode = ReadNumbers(file, object.value.Get("Decode"));
        function->samples = file.UnpackAll(object);
        isRight = isRight && function->sizes.size() == function->domain.size() / 2 && function->sizes.size() <= MAX_INPUTS && !function->range.empty() && (function->bits == 8 || function->bits == 16) && count * static_cast<qint64>(function->bits) / BYTE_BITS <= function->samples.size();
        break;
    }
    case NType::CURVE:
        function->first = ReadNumbers(file, object.value.Get("C0"));
        function->last = ReadNumbers(file, object.value.Get("C1"));
        function->exponent = file.Get(object.value, "N").GetNumber(1);
        function->first = function->first.empty() ? std::vector<double>{ 0 } : function->first;
        function->last = function->last.empty() ? std::vector<double>{ 1 } : function->last;
        isRight = isRight && function->first.size() == function->last.size();
        break;
    case NType::PARTS:
    {
        const NPdfValue parts = file.Get(object.value, "Functions");
        function->bounds = ReadNumbers(file, object.value.Get("Bounds"));
        function->encode = ReadNumbers(file, object.value.Get("Encode"));
        for(const NPdfValue& part : parts.GetItems())
        {
            function->parts.push_back(Open(file, part, depth + 1));
            isRight = isRight && function->parts.back() != nullptr;
        }
        isRight = isRight && !function->parts.empty() && function->bounds.size() + 1 == function->parts.size() && function->encode.size() >= 2 * function->parts.size();
        break;
    }
    case NType::PROGRAM:
    {
        NPdfParser parser(file.UnpackAll(object));
        isRight = isRight && parser.Read(false).IsWord("{");
        function->steps = ReadSteps(parser, 0);
        break;
    }
    }
    return isRight ? function : nullptr;
}

std::vector<NPdfFunction::NStep> NPdfFunction::ReadSteps(NPdfParser& parser, const int depth)
{
    std::vector<NStep> steps;
    for(NPdfValue value = parser.Read(false); value.GetKind() != NPdfKind::FINISH && !value.IsWord("}"); value = parser.Read(false))
    {
        NStep step;
        step.word = value.GetBytes();
        step.number = value.GetNumber();
        if(value.GetKind() == NPdfKind::TRUTH)
        {
            step.number = value.IsTrue() ? 1 : 0;
        }
        else if(value.IsWord("{") && depth < MAX_DEPTH)
        {
            step.steps = ReadSteps(parser, depth + 1);
        }
        steps.push_back(std::move(step));
    }
    return steps;
}

std::vector<double> NPdfFunction::Run(const std::span<const double> input) const
{
    std::vector<double> values;
    for(size_t index = 0; index < this->domain.size() / 2; index++)
    {
        const double value = index < input.size() ? input[index] : 0;
        values.push_back(std::min(std::max(value, this->domain[index * 2]), this->domain[index * 2 + 1]));
    }
    std::vector<double> output;
    switch(this->type)
    {
    case NType::TABLE:
        RunTable(values, output);
        break;
    case NType::CURVE:
        for(size_t index = 0; index < this->first.size(); index++)
        {
            output.push_back(this->first[index] + std::pow(values[0], this->exponent) * (this->last[index] - this->first[index]));
        }
        break;
    case NType::PARTS:
        RunParts(values[0], output);
        break;
    case NType::PROGRAM:
    {
        int left = MAX_STEPS;
        output = values;
        RunSteps(this->steps, output, left);
        break;
    }
    }
    for(size_t index = 0; index < std::min(output.size(), this->range.size() / 2); index++)
    {
        output[index] = std::min(std::max(output[index], this->range[index * 2]), this->range[index * 2 + 1]);
    }
    return output;
}

// The values between the points of the table are mixed.
void NPdfFunction::RunTable(const std::span<const double> input, std::vector<double>& output) const
{
    const size_t inputs = this->sizes.size();
    const size_t outputs = this->range.size() / 2;
    std::vector<qint64> places(inputs);
    std::vector<double> parts(inputs);
    for(size_t index = 0; index < inputs; index++)
    {
        const double top = static_cast<double>(this->sizes[index] - 1);
        const bool hasCode = this->encode.size() >= 2 * inputs;
        const double place = Scale(input[index], this->domain[index * 2], this->domain[index * 2 + 1], hasCode ? this->encode[index * 2] : 0, hasCode ? this->encode[index * 2 + 1] : top);
        const double inside = std::isfinite(place) ? std::clamp(place, 0.0, top) : 0;
        places[index] = static_cast<qint64>(inside);
        parts[index] = inside - static_cast<double>(places[index]);
    }
    const double most = this->bits == 8 ? std::numeric_limits<quint8>::max() : std::numeric_limits<quint16>::max();
    output.assign(outputs, 0);
    for(size_t corner = 0; corner < (size_t{ 1 } << inputs); corner++)
    {
        double weight = 1;
        qint64 sample = 0;
        qint64 step = 1;
        for(size_t index = 0; index < inputs; index++)
        {
            const bool isNext = (corner >> index & 1) != 0;
            weight *= isNext ? parts[index] : 1 - parts[index];
            sample += std::min(places[index] + (isNext ? 1 : 0), this->sizes[index] - 1) * step;
            step *= this->sizes[index];
        }
        for(size_t index = 0; index < outputs && weight > 0; index++)
        {
            const qsizetype place = (sample * static_cast<qint64>(outputs) + static_cast<qint64>(index)) * (this->bits == 8 ? 1 : 2);
            output[index] += weight * (this->bits == 8 ? static_cast<quint8>(this->samples[place]) : qFromBigEndian<quint16>(this->samples.constData() + place));
        }
    }
    for(size_t index = 0; index < outputs; index++)
    {
        const std::vector<double>& target = this->decode.size() >= 2 * outputs ? this->decode : this->range;
        output[index] = Scale(output[index], 0, most, target[index * 2], target[index * 2 + 1]);
    }
}

void NPdfFunction::RunParts(const double input, std::vector<double>& output) const
{
    size_t part = 0;
    while(part < this->bounds.size() && input >= this->bounds[part])
    {
        part++;
    }
    const double start = part == 0 ? this->domain[0] : this->bounds[part - 1];
    const double end = part == this->bounds.size() ? this->domain[1] : this->bounds[part];
    const double value = Scale(input, start, end, this->encode[part * 2], this->encode[part * 2 + 1]);
    output = this->parts[part]->Run(std::span(&value, 1));
}

// A small part of PostScript
void NPdfFunction::RunSteps(const std::span<const NStep> steps, std::vector<double>& stack, int& left)
{
    constexpr double HALF_TURN = 180;
    const auto pop = [&stack]
    {
        const double value = stack.empty() ? 0 : stack.back();
        if(!stack.empty())
        {
            stack.pop_back();
        }
        return value;
    };
    for(size_t index = 0; index < steps.size() && left > 0; index++)
    {
        left--;
        const QByteArray& word = steps[index].word;
        if(stack.size() > MAX_STACK)
        {
            left = 0;
        }
        else if(word.isEmpty())
        {
            stack.push_back(steps[index].number);
        }
        else if(word == "{")
        {
            // The blocks come before the word that uses them.
            const bool hasOther = index + 2 < steps.size() && steps[index + 2].word == "ifelse";
            const bool isTrue = pop() != 0;
            if(isTrue || hasOther)
            {
                RunSteps(steps[isTrue ? index : index + 1].steps, stack, left);
            }
            index += hasOther ? 2 : 1;
        }
        else if(word == "dup")
        {
            stack.push_back(stack.empty() ? 0 : stack.back());
        }
        else if(word == "pop")
        {
            static_cast<void>(pop());
        }
        else if(word == "exch")
        {
            const double second = pop();
            const double first = pop();
            stack.insert(stack.end(), { second, first });
        }
        else if(word == "copy")
        {
            const size_t count = static_cast<size_t>(std::clamp(pop(), 0.0, static_cast<double>(stack.size())));
            const std::vector<double> copies(stack.end() - static_cast<ptrdiff_t>(count), stack.end());
            stack.insert(stack.end(), copies.begin(), copies.end());
        }
        else if(word == "index")
        {
            const double place = pop();
            stack.push_back(place >= 0 && place < static_cast<double>(stack.size()) ? stack[stack.size() - 1 - static_cast<size_t>(place)] : 0);
        }
        else if(word == "roll")
        {
            const double shift = pop();
            const ptrdiff_t count = static_cast<ptrdiff_t>(std::clamp(pop(), 0.0, static_cast<double>(stack.size())));
            if(count > 0 && std::isfinite(shift))
            {
                const ptrdiff_t steady = static_cast<ptrdiff_t>(std::fmod(shift, static_cast<double>(count)));
                std::rotate(stack.end() - count, stack.end() - (steady < 0 ? steady + count : steady), stack.end());
            }
        }
        else if(word == "not" || word == "neg" || word == "abs" || word == "sqrt" || word == "sin" || word == "cos" || word == "ln" || word == "log" || word == "ceiling" || word == "floor" || word == "round" || word == "truncate" || word == "cvi" || word == "cvr")
        {
            const double value = pop();
            const double angle = value * std::numbers::pi / HALF_TURN;
            stack.push_back(word == "not" ? (value == 0 ? 1 : 0) : word == "neg"                     ? -value
                                                               : word == "abs"                       ? std::abs(value)
                                                               : word == "sqrt"                      ? std::sqrt(std::max(value, 0.0))
                                                               : word == "sin"                       ? std::sin(angle)
                                                               : word == "cos"                       ? std::cos(angle)
                                                               : word == "ln"                        ? std::log(std::max(value, std::numeric_limits<double>::min()))
                                                               : word == "log"                       ? std::log10(std::max(value, std::numeric_limits<double>::min()))
                                                               : word == "ceiling"                   ? std::ceil(value)
                                                               : word == "floor"                     ? std::floor(value)
                                                               : word == "round"                     ? std::floor(value + 0.5)
                                                               : word == "truncate" || word == "cvi" ? std::trunc(value)
                                                                                                     : value);
        }
        else
        {
            const double second = pop();
            const double first = pop();
            const auto toBits = [](double value)
            {
                constexpr double LIMIT = 1 << 30;
                return static_cast<int>(std::isfinite(value) ? std::clamp(value, -LIMIT, LIMIT) : 0);
            };
            double result = 0;
            if(word == "add")
            {
                result = first + second;
            }
            else if(word == "sub")
            {
                result = first - second;
            }
            else if(word == "mul")
            {
                result = first * second;
            }
            else if(word == "div")
            {
                result = second != 0 ? first / second : 0;
            }
            else if(word == "idiv")
            {
                result = second != 0 ? std::trunc(first / second) : 0;
            }
            else if(word == "mod")
            {
                result = second != 0 ? std::fmod(first, second) : 0;
            }
            else if(word == "exp")
            {
                result = std::pow(first, second);
            }
            else if(word == "atan")
            {
                result = std::atan2(first, second) * HALF_TURN / std::numbers::pi;
                result = result < 0 ? result + 2 * HALF_TURN : result;
            }
            else if(word == "eq")
            {
                result = first == second ? 1 : 0;
            }
            else if(word == "ne")
            {
                result = first != second ? 1 : 0;
            }
            else if(word == "gt")
            {
                result = first > second ? 1 : 0;
            }
            else if(word == "ge")
            {
                result = first >= second ? 1 : 0;
            }
            else if(word == "lt")
            {
                result = first < second ? 1 : 0;
            }
            else if(word == "le")
            {
                result = first <= second ? 1 : 0;
            }
            else if(word == "and")
            {
                result = toBits(first) & toBits(second);
            }
            else if(word == "or")
            {
                result = toBits(first) | toBits(second);
            }
            else if(word == "xor")
            {
                result = toBits(first) ^ toBits(second);
            }
            stack.push_back(result);
        }
    }
}

}
