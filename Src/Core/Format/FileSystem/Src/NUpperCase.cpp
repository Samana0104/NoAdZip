#include "NUpperCase.h"

#include "NByteBuilder.h"

namespace NoAdZip
{

NUpperCase::NUpperCase()
{
    constexpr uint COUNT = 0x10000;
    constexpr uint ASCII_END = 0x80;
    NByteBuilder out;
    for(uint code = 0; code < COUNT; code++)
    {
        const char32_t upper = QChar::toUpper(static_cast<char32_t>(code));
        // Letters that only become an English one this way would make different names equal.
        const bool isUsed = upper < COUNT && (upper >= ASCII_END || code < ASCII_END);
        out.AddLe(static_cast<quint16>(isUsed ? upper : code));
    }
    this->table = out.GetBytes();
}

const std::vector<quint8>& NUpperCase::GetTable() const
{
    return this->table;
}

QString NUpperCase::Convert(const QString& name) const
{
    QString upper = name;
    for(QChar& letter : upper)
    {
        letter = QChar(qFromLittleEndian<quint16>(this->table.data() + letter.unicode() * sizeof(quint16)));
    }
    return upper;
}

}
