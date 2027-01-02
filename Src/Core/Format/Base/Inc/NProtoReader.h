#pragma once

#include "NByteParser.h"

namespace NoAdZip
{

// Reads the fields of a message in the format of Google's Protocol Buffers.
class NProtoReader final
{
public:
    struct NField
    {
        quint32 number = 0;
        quint64 value = 0; // of a number
        QByteArray data;   // of a text or an inner message
    };

    explicit NProtoReader(const QByteArray& message);

    // Returns nullopt at the end.
    [[nodiscard]] std::optional<NField> Next();

private:
    [[nodiscard]] quint64 ReadNumber();

    NByteParser parser;
};

}
