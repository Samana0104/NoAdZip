#pragma once

#include "NMobiIndex.h"

namespace NoAdZip
{

// One book in a Kindle file: its header, and its text with working links. A file can hold an old and a new form of the same book.
class NMobiBook final
{
public:
    static constexpr quint32 NONE = 0xFFFFFFFF;

    struct NPart
    {
        QString path;
        QByteArray data;
    };

    // first: the record with the header
    NMobiBook(const NPalmDatabase& database, size_t first);

    // True for books since 2011, which consist of many pages
    [[nodiscard]] bool IsNew() const;
    [[nodiscard]] size_t GetFirstPicture() const;
    [[nodiscard]] QByteArray GetValue(quint32 kind) const; // of the extra header
    // The title and others, one on each line
    [[nodiscard]] QString GetInfo() const;
    // The pages, styles, and the list of chapters. pictures: the names of the resources by their number, starting with 1.
    // Throws UNSUPPORTED for books with copy protection.
    [[nodiscard]] std::vector<NPart> MakeParts(const std::vector<QString>& pictures);

    // The record after the end of the old form, or nothing
    [[nodiscard]] std::optional<size_t> GetNewStart() const;

private:
    struct NChange
    {
        qsizetype pos = 0;
        qsizetype size = 0; // of the old text
        QByteArray text;
    };
    struct NPage
    {
        QString path;
        qsizetype start = 0; // in the whole text
        QByteArray text;
        std::vector<NChange> changes;
    };
    struct NChapter
    {
        QString title;
        quint32 depth = 0;
        QByteArray link;
    };

    [[nodiscard]] quint32 GetNumber(quint64 pos, quint32 other) const;
    [[nodiscard]] QString Decode(const QByteArray& bytes) const;
    [[nodiscard]] QByteArray ReadText() const;
    [[nodiscard]] qsizetype GetTailSize(QByteArrayView record, quint32 flags) const;

    std::vector<NPart> MakeOld(QByteArray text, const std::vector<QString>& pictures);
    std::vector<NPart> MakeNew(const QByteArray& text, const std::vector<QString>& pictures);
    void CutPages(const QByteArray& text);
    // Changes links to other parts of the book into paths.
    void FixLinks(NPage& page, const std::vector<QString>& pictures);
    // Makes a link to a place of the whole text, and marks the place.
    [[nodiscard]] QByteArray LinkTo(quint64 pos);
    [[nodiscard]] QByteArray LinkToFragment(quint32 number, quint32 offset);
    [[nodiscard]] std::vector<NChapter> ReadChapters();
    [[nodiscard]] static QByteArray Apply(const QByteArray& text, std::vector<NChange>& changes);
    [[nodiscard]] QByteArray MakeContents(const std::vector<NChapter>& chapters) const;

    const NPalmDatabase& database;
    size_t first = 0;
    QByteArray header;
    quint32 version = 0;
    bool isUtf8 = false;
    std::map<quint32, QByteArray> values;
    std::vector<quint64> fragments; // where they are in the whole text
    std::vector<NPage> pages;
    std::vector<QString> flows; // the names of styles and others by their number
    std::unordered_map<quint64, QByteArray> links;
};

}
