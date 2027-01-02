#pragma once

#include <QByteArray>
#include <QHash>
#include <QStringList>

namespace NoAdZip
{

// Joins web pages and plain texts to the one text that a Kindle book has. Links turn into places in that text.
class NMobiPages final
{
public:
    // pictures: their paths. The number in the text is the place in this list, starting with 1.
    explicit NMobiPages(const QStringList& pictures);

    // Adds a file. path: where it was, because its links start there
    void Add(const QString& path, const QByteArray& data);
    // The title of the first page that has one
    [[nodiscard]] QString GetTitle() const;
    // Returns the finished text.
    [[nodiscard]] QByteArray Finish();

private:
    struct NAttribute
    {
        QByteArray name;
        QByteArray value;
        qsizetype start = 0; // in the page
        qsizetype end = 0;
    };
    struct NLink
    {
        qsizetype pos = 0; // of the number in the text
        QString target;
    };

    void AddPage(const QString& path, QByteArray page);
    void AddTag(const QString& path, QByteArrayView tag);
    [[nodiscard]] static std::vector<NAttribute> ReadAttributes(QByteArrayView tag);
    [[nodiscard]] static QString Resolve(const QString& path, const QByteArray& link);

    static constexpr int NUMBER_SIZE = 10;

    QHash<QString, int> pictures;
    QByteArray text = "<html><head><guide></guide></head><body>";
    QString title;
    std::vector<NLink> links;
    QHash<QString, qsizetype> places; // of pages, and of marks in them after a '#'
};

}
