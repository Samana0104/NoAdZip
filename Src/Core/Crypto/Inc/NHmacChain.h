#pragma once

#include <QByteArray>
#include <QCryptographicHash>

namespace NoAdZip
{

// HMAC for keys made from passwords, which hash their own result again and again. Qt's class starts over each time,
// and this one keeps the two states that come from the password.
class NHmacChain final
{
public:
    // Only for the kinds that Supports says yes to
    NHmacChain(QCryptographicHash::Algorithm algorithm, const QByteArray& password);

    [[nodiscard]] static bool Supports(QCryptographicHash::Algorithm algorithm);
    [[nodiscard]] QByteArray Hash(const QByteArray& data) const;
    // Replaces last with its own hash, rounds times, and adds each of them to sum.
    void Run(QByteArray& last, QByteArray& sum, int rounds) const;

private:
    QCryptographicHash::Algorithm algorithm;
    qsizetype hashSize = 0;
    std::array<quint64, 8> inner{}; // SHA-1 and SHA-256 use the lower half of each number
    std::array<quint64, 8> outer{};
};

}
