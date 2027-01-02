#pragma once

#include <QString>

#include "NByteParser.h"

namespace NoAdZip
{

// A value that Python saved with its "marshal" module. Only the kinds that lists of files need
struct NPythonValue
{
    qint64 number = 0;
    QString text;
    std::vector<NPythonValue> items; // of a list. Names and values of a dictionary come one after another.

    // Throws UNSUPPORTED for other kinds, such as code.
    [[nodiscard]] static NPythonValue Read(const QByteArray& data);
};

}
