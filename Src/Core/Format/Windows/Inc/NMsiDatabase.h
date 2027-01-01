#pragma once

#include <QHash>

#include "NPackItem.h"

namespace NoAdZip
{

// Builds the tables of a Windows installer. Each one becomes a stream of the file.
class NMsiDatabase final
{
public:
    enum class NKind
    {
        TEXT,       // the same in all languages
        LOCAL_TEXT, // can be translated
        SHORT,
        LONG
    };
    struct NColumn
    {
        QString name;
        NKind kind = NKind::TEXT;
        int size = 0; // letters of texts, 0 for no limit
        bool isKey = false;
        bool canBeEmpty = false;
    };
    // An empty text is no value, and so is an empty number.
    using NValue = std::variant<QString, std::optional<int>>;
    using NRow = std::vector<NValue>;

    void AddTable(const QString& name, const std::vector<NColumn>& columns, const std::vector<NRow>& rows);
    // The tables, and the texts that they use
    [[nodiscard]] QList<NPackItem> MakeStreams();

    // Installers pack two letters of a stream name in one character.
    [[nodiscard]] static QString EncodeName(const QString& name, bool isTable);

private:
    struct NTable
    {
        std::vector<NColumn> columns;
        std::vector<std::vector<quint32>> rows; // numbers of texts, and numbers as they are stored
    };

    [[nodiscard]] static std::vector<quint32> GetWidths(const NTable& table, quint32 textWidth);
    [[nodiscard]] quint32 AddText(const QString& text);
    [[nodiscard]] static int GetType(const NColumn& column);

    std::map<QString, NTable> tables;
    QHash<QString, quint32> numbers; // of the texts
    std::vector<QByteArray> texts;
    std::vector<quint32> useCounts;
};

}
