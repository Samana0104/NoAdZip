#pragma once

#include <QByteArray>

namespace NoAdZip
{

// The two ways in which Outlook scrambles its data files. Neither of them needs a password.
class NPstCipher final
{
public:
    NPstCipher() = delete;

    static void Decode(QByteArray& data);
    // key: the number of the block
    static void DecodeWithKey(QByteArray& data, quint32 key);
};

}
