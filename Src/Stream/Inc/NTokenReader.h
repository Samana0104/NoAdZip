#pragma once

#include <QByteArray>

namespace NoAdZip
{

// Splits a text file in memory into words, texts in quotes, and marks such as braces.
class NTokenReader final
{
public:
    struct NRules
    {
        QByteArrayView marks{};       // letters that are words of their own
        QByteArrayView comment{};     // what comes before a comment, which goes on until the line ends
        QByteArrayView separators{};  // letters that count as spaces
        bool hasLongComments = false; // the ones of C
    };

    NTokenReader(QByteArray data, const NRules& rules);

    // The next word, or an empty view at the end. Texts come without their quotes. The view stays valid as long as the reader.
    [[nodiscard]] QByteArrayView Read();
    [[nodiscard]] QByteArrayView Peek();
    // Whether the word from the last Read was a text in quotes, which can be empty
    [[nodiscard]] bool IsText() const;
    [[nodiscard]] bool IsAtEnd();

    // Throw DAMAGED if the next word is something else.
    [[nodiscard]] double ReadNumber();
    [[nodiscard]] quint32 ReadIndex();
    void Expect(QByteArrayView wanted);
    // The rest of the line
    [[nodiscard]] QByteArrayView ReadLine();
    void Skip(quint64 size);
    // Goes back to a place from GetPos.
    void Rewind(qsizetype start);
    // After an opening brace: moves behind the one that closes it.
    void SkipBlock(char open, char close);

    [[nodiscard]] qsizetype GetPos() const;
    [[nodiscard]] QByteArrayView GetPart(qsizetype start, qsizetype end) const;
    // Turns UTF-16 with a mark at the start into UTF-8.
    [[nodiscard]] static QByteArray ToUtf8(const QByteArray& data);

private:
    void SkipSpace();
    [[nodiscard]] bool StartsWith(QByteArrayView text) const;

    QByteArray data;
    NRules rules;
    qsizetype pos = 0;
    bool isText = false;
};

}
