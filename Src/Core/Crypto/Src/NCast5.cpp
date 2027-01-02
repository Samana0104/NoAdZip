#include "NCast5.h"

#include <QFile>
#include <QtEndian>

namespace NoAdZip
{

namespace
{

using NBox = std::array<quint32, 256>;
using NBoxes = std::array<NBox, 8>;
using NKeyBytes = std::array<quint8, NCast5::KEY_SIZE>;

// The tables of the standard
const NBoxes& GetBoxes()
{
    static const NBoxes BOXES = []
    {
        NBoxes boxes{};
        QFile file(QStringLiteral(":/Res/Data/cast5.bin"));
        const QByteArray data = file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
        for(size_t index = 0; index < boxes.size() * boxes[0].size() && (index + 1) * sizeof(quint32) <= static_cast<size_t>(data.size()); index++)
        {
            boxes[index / boxes[0].size()][index % boxes[0].size()] = qFromBigEndian<quint32>(data.constData() + index * sizeof(quint32));
        }
        return boxes;
    }();
    return BOXES;
}

// Which bytes the last four tables are used for. The fifth one uses the table of its row again.
using NRow = std::array<quint8, 5>;

quint32 Look(const NKeyBytes& bytes, const NRow& row, const size_t last)
{
    const NBoxes& boxes = GetBoxes();
    const quint32 value = boxes[4][bytes[row[0]]] ^ boxes[5][bytes[row[1]]] ^ boxes[6][bytes[row[2]]] ^ boxes[7][bytes[row[3]]] ^ boxes[last][bytes[row[4]]];
    return value;
}

// Makes the next 16 bytes from the last ones. Each row uses bytes that the rows before it have made, and one of the old bytes.
struct NStep
{
    std::array<quint8, 4> words; // of the old bytes
    std::array<NRow, 4> rows;
    std::array<quint8, 4> last; // tables
};

constexpr NStep FIRST{ { 0, 2, 3, 1 }, { { { 0xD, 0xF, 0xC, 0xE, 0x8 }, { 0, 2, 1, 3, 0xA }, { 7, 6, 5, 4, 9 }, { 0xA, 9, 0xB, 8, 0xB } } }, { 6, 7, 4, 5 } };
constexpr NStep SECOND{ { 2, 0, 1, 3 }, { { { 5, 7, 4, 6, 0 }, { 0, 2, 1, 3, 2 }, { 7, 6, 5, 4, 1 }, { 0xA, 9, 0xB, 8, 3 } } }, { 6, 7, 4, 5 } };

NKeyBytes Advance(const NKeyBytes& old, const NStep& step)
{
    NKeyBytes bytes{};
    for(size_t index = 0; index < step.rows.size(); index++)
    {
        const NRow& row = step.rows[index];
        // The first row can only use old bytes.
        const NBoxes& boxes = GetBoxes();
        const NKeyBytes& source = index == 0 ? old : bytes;
        quint32 value = qFromBigEndian<quint32>(old.data() + size_t{ step.words[index] } * sizeof(quint32));
        value ^= boxes[4][source[row[0]]] ^ boxes[5][source[row[1]]] ^ boxes[6][source[row[2]]] ^ boxes[7][source[row[3]]] ^ boxes[step.last[index]][old[row[4]]];
        qToBigEndian(value, bytes.data() + index * sizeof(quint32));
    }
    return bytes;
}

}

NCast5::NCast5(const QByteArray& key)
{
    Q_ASSERT(key.size() == KEY_SIZE);
    // The rows for 16 round keys. The same ones are used twice: for the masks, and then for the shifts.
    constexpr std::array<std::array<NRow, 4>, 4> ROWS{ {
        { { { 8, 9, 7, 6, 2 }, { 0xA, 0xB, 5, 4, 6 }, { 0xC, 0xD, 3, 2, 9 }, { 0xE, 0xF, 1, 0, 0xC } } },
        { { { 3, 2, 0xC, 0xD, 8 }, { 1, 0, 0xE, 0xF, 0xD }, { 7, 6, 8, 9, 3 }, { 5, 4, 0xA, 0xB, 7 } } },
        { { { 3, 2, 0xC, 0xD, 9 }, { 1, 0, 0xE, 0xF, 0xC }, { 7, 6, 8, 9, 2 }, { 5, 4, 0xA, 0xB, 6 } } },
        { { { 8, 9, 7, 6, 3 }, { 0xA, 0xB, 5, 4, 7 }, { 0xC, 0xD, 3, 2, 8 }, { 0xE, 0xF, 1, 0, 0xD } } },
    } };
    constexpr size_t FIRST_LAST = 4; // the table for the fifth byte of the first row
    constexpr quint32 SHIFT_MASK = 31;
    NKeyBytes bytes{};
    std::memcpy(bytes.data(), key.constData(), bytes.size());
    for(size_t index = 0; index < 2 * ROUNDS; index++)
    {
        const size_t group = index / 4 % ROWS.size();
        if(index % 4 == 0)
        {
            bytes = Advance(bytes, group % 2 == 0 ? FIRST : SECOND);
        }
        const quint32 value = Look(bytes, ROWS[group][index % 4], FIRST_LAST + index % 4);
        if(index < ROUNDS)
        {
            this->masks[index] = value;
        }
        else
        {
            this->shifts[index - ROUNDS] = static_cast<int>(value & SHIFT_MASK);
        }
    }
}

quint64 NCast5::Encrypt(const quint64 block) const
{
    const NBoxes& boxes = GetBoxes();
    quint32 left = static_cast<quint32>(block >> 32);
    quint32 right = static_cast<quint32>(block);
    for(size_t round = 0; round < ROUNDS; round++)
    {
        const quint32 mask = this->masks[round];
        const size_t kind = round % 3;
        const quint32 mixed = std::rotl(kind == 0 ? mask + right : kind == 1 ? mask ^ right
                                                                             : mask - right,
                                        this->shifts[round]);
        const quint32 first = boxes[0][mixed >> 24];
        const quint32 second = boxes[1][mixed >> 16 & 0xFF];
        const quint32 third = boxes[2][mixed >> 8 & 0xFF];
        const quint32 fourth = boxes[3][mixed & 0xFF];
        const quint32 result = kind == 0 ? ((first ^ second) - third) + fourth : kind == 1 ? ((first - second) + third) ^ fourth
                                                                                           : ((first + second) ^ third) - fourth;
        const quint32 next = left ^ result;
        left = right;
        right = next;
    }
    return quint64{ right } << 32 | left;
}

}
