#include "NSqliteTable.h"

#include <QStringList>

#include "NArchiveError.h"

namespace NoAdZip
{

namespace
{

enum class NTokenKind
{
    WORD,   // keyword, name or number
    QUOTED, // name in "", `` or []
    TEXT,   // in ''
    MARK    // one other character
};

struct NToken
{
    NTokenKind kind = NTokenKind::MARK;
    QString text;

    [[nodiscard]] bool IsMark(char mark) const
    {
        return this->kind == NTokenKind::MARK && this->text == QLatin1Char(mark);
    }

    [[nodiscard]] bool IsWord(QLatin1StringView word) const
    {
        return this->kind == NTokenKind::WORD && this->text.compare(word, Qt::CaseInsensitive) == 0;
    }
};

using NTokens = std::vector<NToken>;

[[noreturn]] void ThrowUnknownTable()
{
    ThrowUnsupported(QStringLiteral("SQLite table"));
}

bool IsWordLetter(QChar letter)
{
    const bool isWordLetter = letter.isLetterOrNumber() || letter == QLatin1Char('_') || letter == QLatin1Char('$') || letter == QLatin1Char('.') || letter.unicode() > 0x7F;
    return isWordLetter;
}

NTokens Split(const QString& statement)
{
    NTokens tokens;
    qsizetype pos = 0;
    while(pos < statement.size())
    {
        const QChar letter = statement.at(pos);
        const QStringView rest = QStringView(statement).sliced(pos);
        if(letter.isSpace())
        {
            pos++;
        }
        else if(rest.startsWith(QLatin1StringView("--")))
        {
            const qsizetype end = statement.indexOf(QLatin1Char('\n'), pos);
            pos = end < 0 ? statement.size() : end + 1;
        }
        else if(rest.startsWith(QLatin1StringView("/*")))
        {
            const qsizetype end = statement.indexOf(QLatin1StringView("*/"), pos + 2);
            pos = end < 0 ? statement.size() : end + 2;
        }
        else if(QLatin1StringView("\"`['").contains(letter))
        {
            const QChar close = letter == QLatin1Char('[') ? QLatin1Char(']') : letter;
            NToken token{ letter == QLatin1Char('\'') ? NTokenKind::TEXT : NTokenKind::QUOTED, {} };
            pos++;
            while(true)
            {
                const qsizetype end = statement.indexOf(close, pos);
                if(end < 0)
                {
                    ThrowUnknownTable();
                }
                token.text += QStringView(statement).sliced(pos, end - pos);
                pos = end + 1;
                // Two quotes stand for one in the text.
                if(close == QLatin1Char(']') || pos >= statement.size() || statement.at(pos) != close)
                {
                    break;
                }
                token.text += close;
                pos++;
            }
            tokens.push_back(std::move(token));
        }
        else if(IsWordLetter(letter))
        {
            const qsizetype start = pos;
            while(pos < statement.size() && IsWordLetter(statement.at(pos)))
            {
                pos++;
            }
            tokens.push_back({ NTokenKind::WORD, statement.sliced(start, pos - start) });
        }
        else
        {
            tokens.push_back({ NTokenKind::MARK, letter });
            pos++;
        }
    }
    return tokens;
}

// The position after the closing bracket of the one at start
size_t SkipBrackets(const NTokens& tokens, size_t start)
{
    int depth = 0;
    for(size_t index = start; index < tokens.size(); index++)
    {
        depth += tokens[index].IsMark('(') ? 1 : 0;
        depth -= tokens[index].IsMark(')') ? 1 : 0;
        if(depth == 0)
        {
            return index + 1;
        }
    }
    ThrowUnknownTable();
}

bool IsOneOf(const NToken& token, std::span<const QLatin1StringView> words)
{
    const bool isOneOf = std::ranges::any_of(words, [&token](QLatin1StringView word)
                                             {
                                                 return token.IsWord(word);
                                             });
    return isOneOf;
}

bool IsReal(const QString& type)
{
    const auto has = [&type](const char* part)
    {
        return type.contains(QLatin1StringView(part), Qt::CaseInsensitive);
    };
    // SQLite looks for these parts in this order.
    const bool isOther = has("INT") || has("CHAR") || has("CLOB") || has("TEXT") || has("BLOB");
    return !isOther && (has("REAL") || has("FLOA") || has("DOUB"));
}

// Reads the value after DEFAULT. Returns nothing for an expression.
std::optional<NSqliteValue> ReadDefault(std::span<const NToken> tokens)
{
    while(tokens.size() >= 2 && tokens.front().IsMark('('))
    {
        const auto end = std::ranges::find_if(tokens, [](const NToken& token)
                                              {
                                                  return token.IsMark(')');
                                              });
        tokens = tokens.subspan(1, static_cast<size_t>(end - tokens.begin()) - 1);
        const bool isSimple = tokens.size() == 1 || (tokens.size() == 2 && (tokens.front().IsMark('-') || tokens.front().IsMark('+')));
        if(!isSimple)
        {
            return std::nullopt;
        }
    }
    const bool isNegative = !tokens.empty() && tokens.front().IsMark('-');
    if(isNegative || (!tokens.empty() && tokens.front().IsMark('+')))
    {
        tokens = tokens.subspan(1);
    }
    if(tokens.empty())
    {
        return std::nullopt;
    }

    const NToken& token = tokens.front();
    NSqliteValue value;
    if(token.IsWord(QLatin1StringView("NULL")))
    {
        return value;
    }
    if(token.IsWord(QLatin1StringView("X")) && tokens.size() > 1 && tokens[1].kind == NTokenKind::TEXT)
    {
        value.kind = NSqliteKind::BLOB;
        value.bytes = QByteArray::fromHex(tokens[1].text.toLatin1());
        return value;
    }
    if(token.IsWord(QLatin1StringView("TRUE")) || token.IsWord(QLatin1StringView("FALSE")))
    {
        value.kind = NSqliteKind::INTEGER;
        value.integer = token.IsWord(QLatin1StringView("TRUE")) ? 1 : 0;
        return value;
    }
    if(token.kind == NTokenKind::WORD && token.text.at(0).isDigit())
    {
        bool isInteger = false;
        const qint64 integer = token.text.startsWith(QLatin1StringView("0x"), Qt::CaseInsensitive) ? token.text.toLongLong(&isInteger, 16) : token.text.toLongLong(&isInteger);
        bool isNumber = false;
        const double real = token.text.toDouble(&isNumber);
        if(!isInteger && !isNumber)
        {
            return std::nullopt;
        }
        value.kind = isInteger ? NSqliteKind::INTEGER : NSqliteKind::REAL;
        value.integer = isNegative ? -integer : integer;
        value.real = isNegative ? -real : real;
        return value;
    }
    if(token.kind == NTokenKind::MARK)
    {
        return std::nullopt;
    }
    value.kind = NSqliteKind::TEXT;
    value.bytes = token.text.toUtf8();
    return value;
}

class NTableParser final
{
public:
    explicit NTableParser(const QString& statement)
        : tokens(Split(statement))
    {
    }

    NSqliteTable Parse()
    {
        // CREATE TABLE name ( definition, definition, ... ) options
        const auto open = std::ranges::find_if(this->tokens, [](const NToken& token)
                                               {
                                                   return token.IsMark('(');
                                               });
        if(open == this->tokens.end())
        {
            ThrowUnknownTable();
        }
        const size_t start = static_cast<size_t>(open - this->tokens.begin());
        const size_t end = SkipBrackets(this->tokens, start);
        size_t first = start + 1;
        for(size_t index = first; index < end;)
        {
            if(index == end - 1 || this->tokens[index].IsMark(','))
            {
                ReadDefinition(std::span(this->tokens).subspan(first, index - first));
                first = ++index;
            }
            else
            {
                index = this->tokens[index].IsMark('(') ? SkipBrackets(this->tokens, index) : index + 1;
            }
        }
        for(size_t index = end; index + 1 < this->tokens.size(); index++)
        {
            const bool isWithout = this->tokens[index].IsWord(QLatin1StringView("WITHOUT")) && this->tokens[index + 1].IsWord(QLatin1StringView("ROWID"));
            this->table.hasRowId = this->table.hasRowId && !isWithout;
        }
        if(this->table.columns.empty())
        {
            ThrowUnknownTable();
        }
        SetStorage();
        return std::move(this->table);
    }

private:
    static constexpr std::array CONSTRAINT_WORDS{ QLatin1StringView("CONSTRAINT"), QLatin1StringView("PRIMARY"), QLatin1StringView("UNIQUE"), QLatin1StringView("CHECK"), QLatin1StringView("FOREIGN") };
    static constexpr std::array COLUMN_WORDS{ QLatin1StringView("CONSTRAINT"), QLatin1StringView("PRIMARY"), QLatin1StringView("NOT"), QLatin1StringView("NULL"),
                                              QLatin1StringView("UNIQUE"), QLatin1StringView("CHECK"), QLatin1StringView("DEFAULT"), QLatin1StringView("COLLATE"),
                                              QLatin1StringView("REFERENCES"), QLatin1StringView("GENERATED"), QLatin1StringView("AS") };

    // Either a column or a rule for the whole table
    void ReadDefinition(std::span<const NToken> definition)
    {
        if(definition.empty())
        {
            ThrowUnknownTable();
        }
        if(IsOneOf(definition.front(), CONSTRAINT_WORDS))
        {
            ReadTableRule(definition);
        }
        else
        {
            ReadColumn(definition);
        }
    }

    void ReadTableRule(std::span<const NToken> definition)
    {
        const auto primary = std::ranges::find_if(definition, [](const NToken& token)
                                                  {
                                                      return token.IsWord(QLatin1StringView("PRIMARY"));
                                                  });
        if(definition.end() - primary < 3)
        {
            return;
        }
        // PRIMARY KEY ( name [COLLATE name] [ASC|DESC], ... )
        bool isName = false;
        for(const NToken& token : std::span(primary + 2, definition.end()))
        {
            if(token.IsMark(')'))
            {
                break;
            }
            if(isName)
            {
                this->keyNames << token.text;
            }
            isName = token.IsMark('(') || token.IsMark(',');
        }
    }

    void ReadColumn(std::span<const NToken> definition)
    {
        NSqliteColumn column;
        column.name = definition.front().text;
        size_t index = 1;
        while(index < definition.size() && !IsOneOf(definition[index], COLUMN_WORDS))
        {
            column.type += (column.type.isEmpty() ? QString() : QStringLiteral(" ")) + definition[index].text;
            index++;
        }
        column.isReal = IsReal(column.type);

        int depth = 0;
        for(; index < definition.size(); index++)
        {
            const NToken& token = definition[index];
            const std::span<const NToken> rest = definition.subspan(index + 1);
            depth += token.IsMark('(') ? 1 : 0;
            depth -= token.IsMark(')') ? 1 : 0;
            if(depth > 0)
            {
                continue;
            }
            if(token.IsWord(QLatin1StringView("PRIMARY")))
            {
                this->keyNames = QStringList{ column.name };
                // An old bug of SQLite that is now a part of the format: this column is not the number of the row.
                this->isKeyDescending = rest.size() > 1 && rest[1].IsWord(QLatin1StringView("DESC"));
            }
            else if(token.IsWord(QLatin1StringView("DEFAULT")))
            {
                column.defaultValue = ReadDefault(rest);
            }
            else if(token.IsWord(QLatin1StringView("AS")))
            {
                column.isVirtual = true;
            }
            else if(token.IsWord(QLatin1StringView("STORED")))
            {
                column.isVirtual = false;
            }
        }
        this->table.columns.push_back(std::move(column));
    }

    // Finds out which value of a row belongs to which column.
    void SetStorage()
    {
        std::vector<NSqliteColumn>& columns = this->table.columns;
        std::vector<size_t> keys;
        for(const QString& name : this->keyNames)
        {
            const auto column = std::ranges::find_if(columns, [&name](const NSqliteColumn& candidate)
                                                     {
                                                         return candidate.name.compare(name, Qt::CaseInsensitive) == 0;
                                                     });
            const size_t index = static_cast<size_t>(column - columns.begin());
            if(column == columns.end())
            {
                ThrowUnknownTable();
            }
            if(std::ranges::find(keys, index) == keys.end())
            {
                keys.push_back(index);
            }
        }
        if(!this->table.hasRowId)
        {
            this->table.storedColumns = keys; // the key comes first
        }
        else if(keys.size() == 1 && !this->isKeyDescending)
        {
            NSqliteColumn& column = columns[keys.front()];
            column.isRowId = column.type.compare(QLatin1StringView("INTEGER"), Qt::CaseInsensitive) == 0;
        }
        for(size_t index = 0; index < columns.size(); index++)
        {
            const bool isKey = !this->table.hasRowId && std::ranges::find(keys, index) != keys.end();
            if(!isKey && !columns[index].isVirtual)
            {
                this->table.storedColumns.push_back(index);
            }
        }
    }

    NTokens tokens;
    NSqliteTable table;
    QStringList keyNames;
    bool isKeyDescending = false;
};

}

NSqliteTable NSqliteTable::Parse(const QString& statement)
{
    NSqliteTable table = NTableParser(statement).Parse();
    return table;
}

}
