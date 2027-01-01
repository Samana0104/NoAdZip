#pragma once

#include "NVoiceTables.h"

namespace NoAdZip
{

// The curve of the tones in a voice. It is stored as lines, which lie close to each other where the voice is loud, and becomes a
// filter that makes the next sample from the ones before.
class NVoiceLines final
{
public:
    static constexpr size_t MAX_ORDER = 16;

    using NLines = std::array<qint32, MAX_ORDER>;
    using NFilter = std::array<qint16, MAX_ORDER>; // the last sample first, where 4096 is 1

    // What a line uses of the tables
    struct NPart
    {
        std::span<const quint8> steps;
        qint32 link = 0;
    };

    NVoiceLines() = delete;

    [[nodiscard]] static NPart GetPart(const NVoiceTables::NLines& tables, size_t book, size_t index);
    // steps: how far each line is from the one of the book
    [[nodiscard]] static NLines Read(const NVoiceTables::NLines& tables, size_t book, std::span<const int> steps);
    [[nodiscard]] static NFilter MakeFilter(const NLines& lines, size_t order);

private:
    static void Spread(const NVoiceTables::NLines& tables, NLines& lines);
};

}
