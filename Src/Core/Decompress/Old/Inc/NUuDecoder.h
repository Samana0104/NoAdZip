#pragma once

#include <QByteArray>

#include "NInputBuffer.h"

namespace NoAdZip
{

enum class NUuKind
{
    UU,
    XX, // the same with other letters
    BASE64,
    YENC // bytes that are nearly as they were, for news groups
};

// Files that were turned into text for old mail programs
class NUuDecoder final : public NByteSource
{
public:
    // input: the lines after the one with the name. There has to be an end mark, except for YENC.
    NUuDecoder(NInputPtr input, NUuKind kind);

    [[nodiscard]] size_t Read(quint8* out, size_t size) override;

    // Decodes one line without its end. Returns nullopt if it is not part of the data.
    [[nodiscard]] static std::optional<QByteArray> DecodeLine(const QByteArray& line, NUuKind kind);
    // True for the line after the last one with data
    [[nodiscard]] static bool IsEnd(const QByteArray& line, NUuKind kind);

private:
    [[nodiscard]] QByteArray ReadLine();

    NInputPtr input;
    NUuKind kind;
    QByteArray data; // from the current line
    qsizetype readPos = 0;
    bool isFinished = false;
};

}
