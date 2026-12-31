#include "NZpaqModel.h"

#include "NArchiveError.h"

namespace NoAdZip
{

namespace
{

using NKind = NZpaqModel::NKind;

constexpr int MAX_STRETCHED = 2047;
constexpr int MAX_WEIGHT = (1 << 19) - 1;
constexpr int ONE = 32767; // the highest probability
constexpr size_t ROW_SIZE = 16;
constexpr size_t STATE_COUNT = 256;
constexpr quint32 COUNT_MASK = 1023; // the low bits of a cell count how often it was used
constexpr quint32 MAX_MATCH = 255;
constexpr size_t REFINE_STEPS = 32;
constexpr quint64 MAX_PROGRAM_STEPS = 1 << 16; // for one byte. Real programs need less than 1000.

// How a bit history changes. Four numbers for each state: the next state after a 0 and after a 1,
// and how many zeros and ones were seen. From libzpaq.
// clang-format off
constexpr std::array<quint8, STATE_COUNT * 4> HISTORY_STATES = {
    1, 2, 0, 0, 3, 5, 1, 0, 4, 6, 0, 1, 7, 9, 2, 0,
    8, 11, 1, 1, 8, 11, 1, 1, 10, 12, 0, 2, 13, 15, 3, 0,
    14, 17, 2, 1, 14, 17, 2, 1, 16, 19, 1, 2, 16, 19, 1, 2,
    18, 20, 0, 3, 21, 23, 4, 0, 22, 25, 3, 1, 22, 25, 3, 1,
    24, 27, 2, 2, 24, 27, 2, 2, 26, 29, 1, 3, 26, 29, 1, 3,
    28, 30, 0, 4, 31, 33, 5, 0, 32, 35, 4, 1, 32, 35, 4, 1,
    34, 37, 3, 2, 34, 37, 3, 2, 36, 39, 2, 3, 36, 39, 2, 3,
    38, 41, 1, 4, 38, 41, 1, 4, 40, 42, 0, 5, 43, 33, 6, 0,
    44, 47, 5, 1, 44, 47, 5, 1, 46, 49, 4, 2, 46, 49, 4, 2,
    48, 51, 3, 3, 48, 51, 3, 3, 50, 53, 2, 4, 50, 53, 2, 4,
    52, 55, 1, 5, 52, 55, 1, 5, 40, 56, 0, 6, 57, 45, 7, 0,
    58, 47, 6, 1, 58, 47, 6, 1, 60, 63, 5, 2, 60, 63, 5, 2,
    62, 65, 4, 3, 62, 65, 4, 3, 64, 67, 3, 4, 64, 67, 3, 4,
    66, 69, 2, 5, 66, 69, 2, 5, 52, 71, 1, 6, 52, 71, 1, 6,
    54, 72, 0, 7, 73, 59, 8, 0, 74, 61, 7, 1, 74, 61, 7, 1,
    76, 63, 6, 2, 76, 63, 6, 2, 78, 81, 5, 3, 78, 81, 5, 3,
    80, 83, 4, 4, 80, 83, 4, 4, 82, 85, 3, 5, 82, 85, 3, 5,
    66, 87, 2, 6, 66, 87, 2, 6, 68, 89, 1, 7, 68, 89, 1, 7,
    70, 90, 0, 8, 91, 59, 9, 0, 92, 77, 8, 1, 92, 77, 8, 1,
    94, 79, 7, 2, 94, 79, 7, 2, 96, 81, 6, 3, 96, 81, 6, 3,
    98, 101, 5, 4, 98, 101, 5, 4, 100, 103, 4, 5, 100, 103, 4, 5,
    82, 105, 3, 6, 82, 105, 3, 6, 84, 107, 2, 7, 84, 107, 2, 7,
    86, 109, 1, 8, 86, 109, 1, 8, 70, 110, 0, 9, 111, 59, 10, 0,
    112, 77, 9, 1, 112, 77, 9, 1, 114, 97, 8, 2, 114, 97, 8, 2,
    116, 99, 7, 3, 116, 99, 7, 3, 62, 101, 6, 4, 62, 101, 6, 4,
    80, 83, 5, 5, 80, 83, 5, 5, 100, 67, 4, 6, 100, 67, 4, 6,
    102, 119, 3, 7, 102, 119, 3, 7, 104, 121, 2, 8, 104, 121, 2, 8,
    86, 123, 1, 9, 86, 123, 1, 9, 70, 124, 0, 10, 125, 59, 11, 0,
    126, 77, 10, 1, 126, 77, 10, 1, 128, 97, 9, 2, 128, 97, 9, 2,
    60, 63, 8, 3, 60, 63, 8, 3, 66, 69, 3, 8, 66, 69, 3, 8,
    104, 131, 2, 9, 104, 131, 2, 9, 86, 133, 1, 10, 86, 133, 1, 10,
    70, 134, 0, 11, 135, 59, 12, 0, 136, 77, 11, 1, 136, 77, 11, 1,
    138, 97, 10, 2, 138, 97, 10, 2, 104, 141, 2, 10, 104, 141, 2, 10,
    86, 143, 1, 11, 86, 143, 1, 11, 70, 144, 0, 12, 145, 59, 13, 0,
    146, 77, 12, 1, 146, 77, 12, 1, 148, 97, 11, 2, 148, 97, 11, 2,
    104, 151, 2, 11, 104, 151, 2, 11, 86, 153, 1, 12, 86, 153, 1, 12,
    70, 154, 0, 13, 155, 59, 14, 0, 156, 77, 13, 1, 156, 77, 13, 1,
    158, 97, 12, 2, 158, 97, 12, 2, 104, 161, 2, 12, 104, 161, 2, 12,
    86, 163, 1, 13, 86, 163, 1, 13, 70, 164, 0, 14, 165, 59, 15, 0,
    166, 77, 14, 1, 166, 77, 14, 1, 168, 97, 13, 2, 168, 97, 13, 2,
    104, 171, 2, 13, 104, 171, 2, 13, 86, 173, 1, 14, 86, 173, 1, 14,
    70, 174, 0, 15, 175, 59, 16, 0, 176, 77, 15, 1, 176, 77, 15, 1,
    178, 97, 14, 2, 178, 97, 14, 2, 104, 181, 2, 14, 104, 181, 2, 14,
    86, 183, 1, 15, 86, 183, 1, 15, 70, 184, 0, 16, 185, 59, 17, 0,
    186, 77, 16, 1, 186, 77, 16, 1, 74, 97, 15, 2, 74, 97, 15, 2,
    104, 89, 2, 15, 104, 89, 2, 15, 86, 187, 1, 16, 86, 187, 1, 16,
    70, 188, 0, 17, 189, 59, 18, 0, 190, 77, 17, 1, 86, 191, 1, 17,
    70, 192, 0, 18, 193, 59, 19, 0, 194, 77, 18, 1, 86, 195, 1, 18,
    70, 196, 0, 19, 193, 59, 20, 0, 197, 77, 19, 1, 86, 198, 1, 19,
    70, 196, 0, 20, 199, 77, 20, 1, 86, 200, 1, 20, 201, 77, 21, 1,
    86, 202, 1, 21, 203, 77, 22, 1, 86, 204, 1, 22, 205, 77, 23, 1,
    86, 206, 1, 23, 207, 77, 24, 1, 86, 208, 1, 24, 209, 77, 25, 1,
    86, 210, 1, 25, 211, 77, 26, 1, 86, 212, 1, 26, 213, 77, 27, 1,
    86, 214, 1, 27, 215, 77, 28, 1, 86, 216, 1, 28, 217, 77, 29, 1,
    86, 218, 1, 29, 219, 77, 30, 1, 86, 220, 1, 30, 221, 77, 31, 1,
    86, 222, 1, 31, 223, 77, 32, 1, 86, 224, 1, 32, 225, 77, 33, 1,
    86, 226, 1, 33, 227, 77, 34, 1, 86, 228, 1, 34, 229, 77, 35, 1,
    86, 230, 1, 35, 231, 77, 36, 1, 86, 232, 1, 36, 233, 77, 37, 1,
    86, 234, 1, 37, 235, 77, 38, 1, 86, 236, 1, 38, 237, 77, 39, 1,
    86, 238, 1, 39, 239, 77, 40, 1, 86, 240, 1, 40, 241, 77, 41, 1,
    86, 242, 1, 41, 243, 77, 42, 1, 86, 244, 1, 42, 245, 77, 43, 1,
    86, 246, 1, 43, 247, 77, 44, 1, 86, 248, 1, 44, 249, 77, 45, 1,
    86, 250, 1, 45, 251, 77, 46, 1, 86, 252, 1, 46, 253, 77, 47, 1,
    86, 254, 1, 47, 253, 77, 48, 1, 86, 254, 1, 48, 0, 0, 0, 0
};
// clang-format on

struct NTables
{
    NTables()
    {
        constexpr double SCALE = 64;
        for(size_t index = 0; index < this->squash.size(); index++)
        {
            const double value = (static_cast<double>(index) - (MAX_STRETCHED + 1)) / SCALE;
            this->squash[index] = static_cast<qint16>((ONE + 1) / (1 + std::exp(-value)));
        }
        for(size_t index = 0; index < this->stretch.size(); index++)
        {
            const double value = static_cast<double>(index) + 0.5;
            this->stretch[index] = static_cast<qint16>(std::floor(std::log(value / (ONE + 1 - value)) * SCALE + 0.5));
        }
        for(size_t index = 0; index < this->rates.size(); index++)
        {
            this->rates[index] = (1U << 17) / (static_cast<quint32>(index) * 2 + 3) * 2;
        }
    }

    std::array<qint16, 4096> squash{};
    std::array<qint16, 32768> stretch{};
    std::array<quint32, 1024> rates{}; // for a cell that was used this often
};

const NTables TABLES;

int Squash(int value)
{
    return TABLES.squash[static_cast<size_t>(value + MAX_STRETCHED + 1)];
}

int Stretch(quint32 probability)
{
    return TABLES.stretch[probability];
}

int LimitStretched(int value)
{
    const int limited = std::clamp(value, -MAX_STRETCHED - 1, MAX_STRETCHED);
    return limited;
}

int LimitWeight(int value)
{
    const int limited = std::clamp(value, -MAX_WEIGHT - 1, MAX_WEIGHT);
    return limited;
}

quint8 GetNextState(quint8 state, int bit)
{
    return HISTORY_STATES[static_cast<size_t>(state) * 4 + static_cast<size_t>(bit)];
}

// The probability of a 1 after this history, with 23 bits
quint32 GetFirstGuess(size_t state)
{
    const quint32 zeros = HISTORY_STATES[state * 4 + 2];
    const quint32 ones = HISTORY_STATES[state * 4 + 3];
    return ((ones * 2 + 1) << 22) / (zeros + ones + 1);
}

size_t GetCount(quint8 bits)
{
    if(bits > NZpaqMachine::MAX_BITS)
    {
        ThrowDamaged();
    }
    return size_t{ 1 } << bits;
}

}

size_t NZpaqModel::GetDescriptionSize(quint8 kind)
{
    constexpr std::array<quint8, 10> SIZES = { 0, 2, 3, 2, 3, 4, 6, 6, 3, 5 };
    if(kind == 0 || kind >= SIZES.size())
    {
        ThrowDamaged();
    }
    return SIZES[kind];
}

quint64 NZpaqModel::GetMemory(const std::vector<NComponent>& components)
{
    quint64 total = 0;
    for(const NComponent& component : components)
    {
        const auto& args = component.args;
        switch(component.kind)
        {
        case NKind::DIRECT:
            total += GetCount(args[0]) * sizeof(quint32);
            break;
        case NKind::HISTORY:
        case NKind::HISTORY_MIX:
            total += GetCount(args[0]) * 4 * ROW_SIZE;
            break;
        case NKind::MATCH:
            total += GetCount(args[0]) * sizeof(quint32) + GetCount(args[1]);
            break;
        case NKind::MIX_TWO:
            total += GetCount(args[0]) * sizeof(quint32);
            break;
        case NKind::MIX:
            total += GetCount(args[0]) * args[2] * sizeof(qint32);
            break;
        case NKind::REFINE:
            total += GetCount(args[0]) * REFINE_STEPS * sizeof(quint32);
            break;
        default:
            break;
        }
    }
    return total;
}

NZpaqModel::NZpaqModel(const std::vector<NComponent>& components, NZpaqMachine machine)
    : contexts(components.size())
    , predictions(components.size())
    , machine(std::move(machine))
{
    this->states.reserve(components.size());
    for(const NComponent& component : components)
    {
        this->states.emplace_back().info = component;
        Prepare(this->states.size() - 1);
    }
}

void NZpaqModel::Prepare(size_t index)
{
    constexpr quint32 HALF = 0x80000000;
    NState& state = this->states[index];
    const auto& args = state.info.args;
    const auto checkInput = [index](size_t input)
    {
        if(input >= index)
        {
            ThrowDamaged();
        }
    };
    switch(state.info.kind)
    {
    case NKind::CONSTANT:
        this->predictions[index] = (args[0] - 128) * 4;
        break;
    case NKind::DIRECT:
        state.cells.assign(GetCount(args[0]), HALF);
        state.limit = args[1] * 4U;
        break;
    case NKind::HISTORY:
        state.rows.resize(GetCount(args[0]) * 4 * ROW_SIZE);
        for(size_t history = 0; history < STATE_COUNT; history++)
        {
            state.cells.push_back(GetFirstGuess(history));
        }
        break;
    case NKind::MATCH:
        state.cells.resize(GetCount(args[0]));
        state.rows.resize(GetCount(args[1]));
        state.rows[0] = 1;
        break;
    case NKind::AVERAGE:
        checkInput(args[0]);
        checkInput(args[1]);
        break;
    case NKind::MIX_TWO:
        checkInput(args[1]);
        checkInput(args[2]);
        state.weights.assign(GetCount(args[0]), 1 << 15);
        break;
    case NKind::MIX:
        checkInput(args[1]);
        if(args[2] == 0 || args[2] > index - args[1])
        {
            ThrowDamaged();
        }
        state.weights.assign(GetCount(args[0]) * args[2], (1 << 16) / args[2]);
        state.limit = static_cast<quint32>(GetCount(args[0]) - 1);
        break;
    case NKind::HISTORY_MIX:
        checkInput(args[1]);
        state.rows.resize(GetCount(args[0]) * 4 * ROW_SIZE);
        for(size_t history = 0; history < STATE_COUNT; history++)
        {
            state.weights.push_back(1 << 15);
            state.weights.push_back(LimitWeight(Stretch(GetFirstGuess(history) >> 8) * 1024));
        }
        break;
    case NKind::REFINE:
        checkInput(args[1]);
        state.limit = args[3] * 4U;
        if(args[2] > state.limit)
        {
            ThrowDamaged();
        }
        state.cells.resize(GetCount(args[0]) * REFINE_STEPS);
        for(size_t cell = 0; cell < state.cells.size(); cell++)
        {
            const int stretched = static_cast<int>(cell % REFINE_STEPS) * 64 - 992;
            state.cells[cell] = static_cast<quint32>(Squash(stretched)) << 17 | args[2];
        }
        break;
    }
}

size_t NZpaqModel::FindRow(std::vector<quint8>& rows, int bits, quint32 context)
{
    // The first byte of a row is a check of the context, and the second one tells how much is known.
    const quint8 check = static_cast<quint8>(static_cast<quint64>(context) >> bits);
    const size_t first = static_cast<size_t>(context) * ROW_SIZE & (rows.size() - ROW_SIZE);
    const std::array<size_t, 3> places = { first, first ^ ROW_SIZE, first ^ (2 * ROW_SIZE) };
    for(const size_t place : places)
    {
        if(rows[place] == check)
        {
            return place;
        }
    }
    size_t worst = places[2];
    if(rows[places[0] + 1] <= rows[places[1] + 1] && rows[places[0] + 1] <= rows[places[2] + 1])
    {
        worst = places[0];
    }
    else if(rows[places[1] + 1] < rows[places[2] + 1])
    {
        worst = places[1];
    }
    std::memset(rows.data() + worst, 0, ROW_SIZE);
    rows[worst] = check;
    return worst;
}

int NZpaqModel::Predict()
{
    const size_t bitCell = this->bitContext & (ROW_SIZE - 1);
    const bool isNewRow = this->partialByte == 1 || (this->partialByte & 0xF0) == 16; // for each half of a byte
    int* const predictions = this->predictions.data();
    for(size_t index = 0; index < this->states.size(); index++)
    {
        NState& state = this->states[index];
        const auto& args = state.info.args;
        const quint32 context = this->contexts[index];
        int& result = predictions[index];
        switch(state.info.kind)
        {
        case NKind::CONSTANT:
            break;
        case NKind::DIRECT:
            state.cell = (context ^ this->bitContext) & (state.cells.size() - 1);
            result = Stretch(state.cells[state.cell] >> 17);
            break;
        case NKind::HISTORY:
            if(isNewRow)
            {
                state.row = FindRow(state.rows, args[0] + 2, context + 16 * this->partialByte);
            }
            state.cell = state.rows[state.row + bitCell];
            result = Stretch(state.cells[state.cell] >> 8);
            break;
        case NKind::MATCH:
            result = 0;
            if(state.matchSize > 0)
            {
                state.expectedBit = state.rows[(state.position - state.distance) & (state.rows.size() - 1)] >> (7 - state.bitCount) & 1;
                const int trust = 2048 / static_cast<int>(state.matchSize);
                result = Stretch(static_cast<quint32>(state.expectedBit == 1 ? -trust : trust) & ONE);
            }
            break;
        case NKind::AVERAGE:
            result = (predictions[args[0]] * args[2] + predictions[args[1]] * (256 - args[2])) >> 8;
            break;
        case NKind::MIX_TWO:
        {
            state.cell = (context + (this->partialByte & args[4])) & (state.weights.size() - 1);
            const int weight = state.weights[state.cell];
            result = (weight * predictions[args[1]] + ((1 << 16) - weight) * predictions[args[2]]) >> 16;
            break;
        }
        case NKind::MIX:
        {
            state.cell = static_cast<size_t>((context + (this->partialByte & args[4])) & state.limit) * args[2];
            const qint32* const weights = state.weights.data() + state.cell;
            int sum = 0;
            for(size_t input = 0; input < args[2]; input++)
            {
                sum += (weights[input] >> 8) * predictions[args[1] + input];
            }
            result = LimitStretched(sum >> 8);
            break;
        }
        case NKind::HISTORY_MIX:
            if(isNewRow)
            {
                state.row = FindRow(state.rows, args[0] + 2, context + 16 * this->partialByte);
            }
            state.cell = state.rows[state.row + bitCell];
            result = LimitStretched((state.weights[state.cell * 2] * predictions[args[1]] + state.weights[state.cell * 2 + 1] * 64) >> 16);
            break;
        case NKind::REFINE:
        {
            const quint32 position = static_cast<quint32>(std::clamp(predictions[args[1]] + 992, 0, 1983));
            const quint32 weight = position % 64;
            // The context alone selects the row, so there is always a next cell.
            const size_t first = ((context + this->partialByte) * REFINE_STEPS & (state.cells.size() - 1)) + position / 64;
            result = Stretch(((state.cells[first] >> 10) * (64 - weight) + (state.cells[first + 1] >> 10) * weight) >> 13);
            state.cell = first + weight / 32;
            break;
        }
        }
    }
    const int prediction = Squash(this->predictions.back());
    return prediction;
}

void NZpaqModel::Train(NState& state, int bit)
{
    quint32& cell = state.cells[state.cell];
    const quint32 count = cell & COUNT_MASK;
    const int error = bit * ONE - static_cast<int>(cell >> 17);
    cell += (static_cast<quint32>(error) * TABLES.rates[count]) & ~COUNT_MASK;
    cell += count < state.limit ? 1 : 0;
}

void NZpaqModel::UpdateMatch(NState& state, quint32 context, int bit) const
{
    const size_t mask = state.rows.size() - 1;
    if(state.expectedBit != bit)
    {
        state.matchSize = 0;
    }
    quint8& last = state.rows[state.position];
    last = static_cast<quint8>(last * 2 + bit);
    state.bitCount++;
    if(state.bitCount < 8)
    {
        return;
    }
    state.bitCount = 0;
    state.position = (state.position + 1) & static_cast<quint32>(mask);
    quint32& known = state.cells[context & (state.cells.size() - 1)];
    if(state.matchSize == 0)
    {
        state.distance = state.position - known;
        if((state.distance & mask) != 0)
        {
            while(state.matchSize < MAX_MATCH && state.rows[(state.position - state.matchSize - 1) & mask] == state.rows[(state.position - state.matchSize - state.distance - 1) & mask])
            {
                state.matchSize++;
            }
        }
    }
    else if(state.matchSize < MAX_MATCH)
    {
        state.matchSize++;
    }
    known = state.position;
}

void NZpaqModel::Update(int bit)
{
    constexpr int ROUND = 1 << 12;
    const size_t bitCell = this->bitContext & (ROW_SIZE - 1);
    const int* const predictions = this->predictions.data();
    for(size_t index = 0; index < this->states.size(); index++)
    {
        NState& state = this->states[index];
        const auto& args = state.info.args;
        const int error = bit * ONE - Squash(predictions[index]);
        switch(state.info.kind)
        {
        case NKind::CONSTANT:
        case NKind::AVERAGE:
            break;
        case NKind::DIRECT:
        case NKind::REFINE:
            Train(state, bit);
            break;
        case NKind::HISTORY:
        {
            quint8& history = state.rows[state.row + bitCell];
            history = GetNextState(history, bit);
            quint32& cell = state.cells[state.cell];
            cell += static_cast<quint32>((bit * ONE - static_cast<int>(cell >> 8)) >> 2);
            break;
        }
        case NKind::MATCH:
            UpdateMatch(state, this->contexts[index], bit);
            break;
        case NKind::MIX_TWO:
        {
            const int change = (error * args[3] >> 5) * (predictions[args[1]] - predictions[args[2]]);
            qint32& weight = state.weights[state.cell];
            weight = std::clamp(weight + ((change + ROUND) >> 13), 0, (1 << 16) - 1);
            break;
        }
        case NKind::MIX:
        {
            const int scaled = error * args[3] >> 4;
            qint32* const weights = state.weights.data() + state.cell;
            for(size_t input = 0; input < args[2]; input++)
            {
                weights[input] = LimitWeight(weights[input] + ((scaled * predictions[args[1] + input] + ROUND) >> 13));
            }
            break;
        }
        case NKind::HISTORY_MIX:
        {
            qint32* const weights = state.weights.data() + state.cell * 2;
            weights[0] = LimitWeight(weights[0] + ((error * predictions[args[1]] + ROUND) >> 13));
            weights[1] = LimitWeight(weights[1] + ((error + 16) >> 5));
            state.rows[state.row + bitCell] = GetNextState(static_cast<quint8>(state.cell), bit);
            break;
        }
        }
    }

    this->partialByte = this->partialByte * 2 + static_cast<quint32>(bit);
    if(this->partialByte >= 256)
    {
        this->machine.Start(this->partialByte - 256);
        quint64 steps = MAX_PROGRAM_STEPS;
        static_cast<void>(this->machine.Run(nullptr, 0, steps));
        for(size_t index = 0; index < this->contexts.size(); index++)
        {
            this->contexts[index] = this->machine.GetHash(index);
        }
        this->partialByte = 1;
        this->bitContext = 1;
    }
    else if(this->partialByte >= 16 && this->partialByte < 32)
    {
        this->bitContext = (this->bitContext & 0xF) << 5 | static_cast<quint32>(bit) << 4 | 1;
    }
    else
    {
        this->bitContext = (this->bitContext & 0x1F0) | ((this->bitContext * 2 + static_cast<quint32>(bit)) & 0xF);
    }
}

}
