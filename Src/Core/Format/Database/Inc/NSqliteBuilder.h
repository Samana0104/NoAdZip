#pragma once

#include "NByteBuilder.h"
#include "NFileWriter.h"

namespace NoAdZip
{

// Writes the pages of a SQLite database. Every table is a tree whose leaves come in the order of the rows.
class NSqliteBuilder final
{
public:
    explicit NSqliteBuilder(NFileWriter& out);

    // The values of a row
    class NRecord final
    {
    public:
        void AddNull();
        void AddInteger(qint64 value);
        void AddReal(double value);
        void AddText(const QByteArray& text);
        void AddBlob(const QByteArray& data);
        [[nodiscard]] QByteArray GetBytes() const;

    private:
        QByteArray kinds;
        QByteArray values;
    };

    // Rows get the numbers 1, 2, and so on.
    void AddRow(const NRecord& record);
    // Ends the table. statement: the CREATE TABLE for it
    void FinishTable(const QByteArray& name, const QByteArray& statement);
    // Writes the first page, which lists the tables.
    void Finish();

private:
    static constexpr size_t PAGE_BYTES = 4096;
    static constexpr size_t FILE_HEADER_SIZE = 100;
    static constexpr size_t LEAF_HEADER_SIZE = 8;
    static constexpr size_t BRANCH_HEADER_SIZE = 12;

    // A page that is not full yet
    struct NPage
    {
        std::vector<QByteArray> cells;
        size_t size = 0; // of the cells with their places
    };
    struct NChild
    {
        quint32 page = 0;
        quint64 lastRow = 0;
    };

    [[nodiscard]] static QByteArray ToVarint(quint64 value);
    [[nodiscard]] QByteArray MakeCell(const QByteArray& record, quint64 row);
    [[nodiscard]] quint32 AddPage(const std::vector<quint8>& data);
    // rightChild: only for branches. start: where the page begins after the header of the file
    [[nodiscard]] static std::vector<quint8> MakePage(const NPage& page, std::optional<quint32> rightChild, size_t start);
    void FinishLeaf();
    [[nodiscard]] static std::vector<quint8> MakeBranch(std::span<const NChild> group, size_t start);
    // Builds the levels above the leaves until all children fit on one page. Returns that page.
    [[nodiscard]] std::vector<quint8> MakeRoot(size_t start);

    NFileWriter& out;
    quint32 pageCount = 1; // The first page comes last.
    NPage leaf;
    size_t leafRoom = PAGE_BYTES - LEAF_HEADER_SIZE;
    std::vector<NChild> children; // the finished leaves of the table
    quint64 rowCount = 0;
    std::vector<NRecord> schema;
};

}
