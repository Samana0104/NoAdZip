#pragma once

#include <QByteArray>

namespace NoAdZip
{

enum class NPdfKind : quint8
{
    NOTHING,
    TRUTH,
    NUMBER,
    NAME,
    TEXT,
    LIST,
    MAP,
    LINK, // to an object
    WORD, // such as an operator of a page
    FINISH
};

// A value in a PDF file. Copies are cheap.
class NPdfValue final
{
public:
    NPdfValue() = default;
    explicit NPdfValue(NPdfKind kind, double number = 0);
    NPdfValue(NPdfKind kind, QByteArray bytes);
    // items: for a map, each name comes before its value
    NPdfValue(NPdfKind kind, std::vector<NPdfValue> items);

    [[nodiscard]] static NPdfValue MakeLink(quint32 object, quint32 generation);

    [[nodiscard]] NPdfKind GetKind() const;
    [[nodiscard]] bool IsName(QByteArrayView name) const;
    [[nodiscard]] bool IsWord(QByteArrayView word) const;
    [[nodiscard]] bool IsTrue() const;
    [[nodiscard]] double GetNumber(double other = 0) const;
    [[nodiscard]] qint64 GetInteger(qint64 other = 0) const;
    [[nodiscard]] quint32 GetObject() const; // of a link
    [[nodiscard]] quint32 GetGeneration() const;
    [[nodiscard]] const QByteArray& GetBytes() const&; // of names, texts, and words
    [[nodiscard]] QByteArray GetBytes() const&&;
    [[nodiscard]] std::span<const NPdfValue> GetItems() const&;
    std::span<const NPdfValue> GetItems() const&& = delete; // the items would be gone at once
    // A value in a map. Returns NOTHING if it is not there.
    [[nodiscard]] const NPdfValue& Get(QByteArrayView name) const&;
    [[nodiscard]] NPdfValue Get(QByteArrayView name) const&&;

private:
    NPdfKind kind = NPdfKind::NOTHING;
    quint32 generation = 0;
    double number = 0;
    QByteArray bytes;
    std::shared_ptr<const std::vector<NPdfValue>> items;
};

}
