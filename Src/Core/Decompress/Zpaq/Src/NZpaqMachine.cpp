#include "NZpaqMachine.h"

#include "NArchiveError.h"

namespace NoAdZip
{

namespace
{

// Most codes consist of an operation and an operand: A, B, C, D, the values that B, C and D point to, and a number.
constexpr quint8 FIRST_COPY = 64;
constexpr quint8 FIRST_MATH = 128;
constexpr quint8 END_MATH = 240;
constexpr quint8 LONG_JUMP = 255;
constexpr int OPERAND_BITS = 3;
constexpr quint8 OPERAND_MASK = 7;
constexpr quint32 HASH_ADD = 512;
constexpr quint32 HASH_FACTOR = 773;
constexpr quint32 SHIFT_MASK = 31;

}

NZpaqMachine::NZpaqMachine(std::span<const quint8> program, int hashBits, int memoryBits)
    : code(program.size() + 2 * GUARD_SIZE + sizeof(quint32))
    , codeSize(program.size())
    , hashes(size_t{ 1 } << hashBits)
    , memory(size_t{ 1 } << memoryBits)
{
    std::ranges::copy(program, this->code.begin() + GUARD_SIZE);
}

void NZpaqMachine::Start(quint32 input)
{
    this->a = input;
    this->pos = GUARD_SIZE;
}

quint32 NZpaqMachine::GetHash(size_t index) const
{
    return this->hashes[index & (this->hashes.size() - 1)];
}

quint64 NZpaqMachine::GetArraySize() const
{
    return this->hashes.size() + this->memory.size();
}

bool NZpaqMachine::Run(std::vector<quint8>* out, size_t maxOut, quint64& steps)
{
    // Local copies, so that the compiler can keep them in processor registers
    quint32 a = this->a;
    quint32 b = this->b;
    quint32 c = this->c;
    quint32 d = this->d;
    bool flag = this->flag;
    const quint8* const code = this->code.data();
    const quint8* next = code + this->pos;
    quint8* const memory = this->memory.data();
    quint32* const hashes = this->hashes.data();
    const size_t memoryMask = this->memory.size() - 1;
    const size_t hashMask = this->hashes.size() - 1;
    quint64 left = steps;
    const auto jump = [&next](bool isTaken)
    {
        next += isTaken ? static_cast<qint8>(*next) + 1 : 1;
    };
    // The five simple codes that every value has
    const auto change = [&a](auto& value, int operation)
    {
        using NValue = std::remove_reference_t<decltype(value)>;
        switch(operation)
        {
        case 0:
        {
            const NValue old = value;
            value = static_cast<NValue>(a);
            a = (a & ~static_cast<quint32>(std::numeric_limits<NValue>::max())) | old;
            break;
        }
        case 1:
            value++;
            break;
        case 2:
            value--;
            break;
        case 3:
            value = static_cast<NValue>(~value);
            break;
        case 4:
            value = 0;
            break;
        default:
            ThrowDamaged();
        }
    };

    bool isDone = false;
    while(true)
    {
        if(left == 0) [[unlikely]]
        {
            ThrowDamaged();
        }
        left--;
        const quint8 op = *next++;
        const int operation = op >> OPERAND_BITS;
        if(op >= FIRST_COPY && op < END_MATH)
        {
            quint32 value = 0;
            switch(op & OPERAND_MASK)
            {
            case 0:
                value = a;
                break;
            case 1:
                value = b;
                break;
            case 2:
                value = c;
                break;
            case 3:
                value = d;
                break;
            case 4:
                value = memory[b & memoryMask];
                break;
            case 5:
                value = memory[c & memoryMask];
                break;
            case 6:
                value = hashes[d & hashMask];
                break;
            default:
                value = *next++;
                break;
            }
            switch(operation)
            {
            case FIRST_COPY / 8:
                a = value;
                break;
            case FIRST_COPY / 8 + 1:
                b = value;
                break;
            case FIRST_COPY / 8 + 2:
                c = value;
                break;
            case FIRST_COPY / 8 + 3:
                d = value;
                break;
            case FIRST_COPY / 8 + 4:
                memory[b & memoryMask] = static_cast<quint8>(value);
                break;
            case FIRST_COPY / 8 + 5:
                memory[c & memoryMask] = static_cast<quint8>(value);
                break;
            case FIRST_COPY / 8 + 6:
                hashes[d & hashMask] = value;
                break;
            case FIRST_MATH / 8:
                a += value;
                break;
            case FIRST_MATH / 8 + 1:
                a -= value;
                break;
            case FIRST_MATH / 8 + 2:
                a *= value;
                break;
            case FIRST_MATH / 8 + 3:
                a = value == 0 ? 0 : a / value;
                break;
            case FIRST_MATH / 8 + 4:
                a = value == 0 ? 0 : a % value;
                break;
            case FIRST_MATH / 8 + 5:
                a &= value;
                break;
            case FIRST_MATH / 8 + 6:
                a &= ~value;
                break;
            case FIRST_MATH / 8 + 7:
                a |= value;
                break;
            case FIRST_MATH / 8 + 8:
                a ^= value;
                break;
            case FIRST_MATH / 8 + 9:
                a <<= value & SHIFT_MASK;
                break;
            case FIRST_MATH / 8 + 10:
                a >>= value & SHIFT_MASK;
                break;
            case FIRST_MATH / 8 + 11:
                flag = a == value;
                break;
            case FIRST_MATH / 8 + 12:
                flag = a < value;
                break;
            case FIRST_MATH / 8 + 13:
                flag = a > value;
                break;
            default:
                ThrowDamaged();
            }
            continue;
        }
        switch(op)
        {
        case 0: // also what is around the code
            ThrowDamaged();
        case 7: // A=R N
            a = this->registers[*next++];
            break;
        case 15: // B=R N
            b = this->registers[*next++];
            break;
        case 23: // C=R N
            c = this->registers[*next++];
            break;
        case 31: // D=R N
            d = this->registers[*next++];
            break;
        case 39: // JT N
            jump(flag);
            break;
        case 47: // JF N
            jump(!flag);
            break;
        case 55: // R=A N
            this->registers[*next++] = a;
            break;
        case 56: // HALT
            isDone = true;
            break;
        case 57: // OUT
            if(out)
            {
                out->push_back(static_cast<quint8>(a));
            }
            break;
        case 59: // HASH
            a = (a + memory[b & memoryMask] + HASH_ADD) * HASH_FACTOR;
            break;
        case 60: // HASHD
            hashes[d & hashMask] = (hashes[d & hashMask] + a + HASH_ADD) * HASH_FACTOR;
            break;
        case 63: // JMP N
            jump(true);
            break;
        case LONG_JUMP:
        {
            const size_t target = next[0] | static_cast<size_t>(next[1]) << 8;
            if(target >= this->codeSize)
            {
                ThrowDamaged();
            }
            next = code + GUARD_SIZE + target;
            break;
        }
        default:
            switch(operation)
            {
            case 0:
                change(a, op & OPERAND_MASK);
                break;
            case 1:
                change(b, op & OPERAND_MASK);
                break;
            case 2:
                change(c, op & OPERAND_MASK);
                break;
            case 3:
                change(d, op & OPERAND_MASK);
                break;
            case 4:
                change(memory[b & memoryMask], op & OPERAND_MASK);
                break;
            case 5:
                change(memory[c & memoryMask], op & OPERAND_MASK);
                break;
            case 6:
                change(hashes[d & hashMask], op & OPERAND_MASK);
                break;
            default:
                ThrowDamaged();
            }
            break;
        }
        if(isDone || (out && out->size() >= maxOut))
        {
            break;
        }
    }

    this->a = a;
    this->b = b;
    this->c = c;
    this->d = d;
    this->flag = flag;
    this->pos = static_cast<size_t>(next - code);
    steps = left;
    return isDone;
}

}
