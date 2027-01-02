#pragma once

#include <QByteArray>

namespace NoAdZip
{

// Packs one part of a text for Kindle and Palm computers.
class NPalmDocPacker final
{
public:
    static constexpr qsizetype PART_SIZE = 4096;

    NPalmDocPacker() = delete;

    // text: at most PART_SIZE bytes
    [[nodiscard]] static QByteArray Pack(QByteArrayView text);
};

}
