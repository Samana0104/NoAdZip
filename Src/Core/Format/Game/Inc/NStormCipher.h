#pragma once

#include <QByteArray>
#include <QtEndian>

namespace NoAdZip
{

// The encryption of MPQ, which needs no password: the keys are made from the names of the files.
class NStormCipher final
{
public:
    enum class NHashKind : quint32
    {
        PLACE = 0, // in the hash table
        NAME_A = 1,
        NAME_B = 2,
        KEY = 3
    };

    [[nodiscard]] static quint32 Hash(const QByteArray& name, NHashKind kind)
    {
        const NTable& table = GetTable();
        quint32 first = 0x7FED7FED;
        quint32 second = 0xEEEEEEEE;
        for(const char letter : name)
        {
            quint8 value = static_cast<quint8>(letter == '/' ? '\\' : letter);
            value = value >= 'a' && value <= 'z' ? static_cast<quint8>(value - 'a' + 'A') : value;
            first = table[static_cast<quint32>(kind) * 256 + value] ^ (first + second);
            second = value + first + second + (second << 5) + 3;
        }
        return first;
    }

    // Bytes after the last whole number are not encrypted.
    static void Decrypt(quint8* data, size_t size, quint32 key)
    {
        const NTable& table = GetTable();
        quint32 seed = 0xEEEEEEEE;
        for(size_t position = 0; position + sizeof(quint32) <= size; position += sizeof(quint32))
        {
            seed += table[KEY_PART + (key & 0xFF)];
            const quint32 value = qFromLittleEndian<quint32>(data + position) ^ (key + seed);
            key = ((~key << 21) + 0x11111111) | (key >> 11);
            seed = value + seed + (seed << 5) + 3;
            qToLittleEndian(value, data + position);
        }
    }

    // The opposite of Decrypt
    static void Encrypt(quint8* data, size_t size, quint32 key)
    {
        const NTable& table = GetTable();
        quint32 seed = 0xEEEEEEEE;
        for(size_t position = 0; position + sizeof(quint32) <= size; position += sizeof(quint32))
        {
            seed += table[KEY_PART + (key & 0xFF)];
            const quint32 value = qFromLittleEndian<quint32>(data + position);
            qToLittleEndian(value ^ (key + seed), data + position);
            key = ((~key << 21) + 0x11111111) | (key >> 11);
            seed = value + seed + (seed << 5) + 3;
        }
    }

    // Finds the key of data whose first number is known. isValid checks the second one.
    [[nodiscard]] static std::optional<quint32> FindKey(quint32 firstEncrypted, quint32 secondEncrypted, quint32 first, const std::function<bool(quint32)>& isValid)
    {
        const NTable& table = GetTable();
        const quint32 sum = (firstEncrypted ^ first) - 0xEEEEEEEE; // the key plus a number from the table
        for(quint32 low = 0; low < 256; low++)
        {
            const quint32 key = sum - table[KEY_PART + low];
            if((key & 0xFF) != low)
            {
                continue;
            }
            quint32 seed = 0xEEEEEEEE + table[KEY_PART + low];
            seed = first + seed + (seed << 5) + 3;
            const quint32 nextKey = ((~key << 21) + 0x11111111) | (key >> 11);
            seed += table[KEY_PART + (nextKey & 0xFF)];
            if(isValid(secondEncrypted ^ (nextKey + seed)))
            {
                return key;
            }
        }
        return std::nullopt;
    }

private:
    static constexpr size_t TABLE_SIZE = 0x500;
    static constexpr size_t KEY_PART = 0x400;
    using NTable = std::array<quint32, TABLE_SIZE>;

    [[nodiscard]] static const NTable& GetTable()
    {
        static const NTable table = []
        {
            NTable result{};
            quint32 seed = 0x100001;
            const auto next = [&seed]
            {
                seed = (seed * 125 + 3) % 0x2AAAAB;
                return seed & 0xFFFF;
            };
            for(size_t column = 0; column < 256; column++)
            {
                for(size_t index = column; index < TABLE_SIZE; index += 256)
                {
                    const quint32 high = next() << 16;
                    result[index] = high | next();
                }
            }
            return result;
        }();
        return table;
    }
};

}
