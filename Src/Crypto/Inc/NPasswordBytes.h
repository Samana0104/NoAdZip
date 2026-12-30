#pragma once

#include <QByteArray>
#include <QString>

#include "NByteSource.h"

namespace NoAdZip
{

// Many formats do not say how the letters of a password become bytes. This matters only for letters outside of ASCII.
class NPasswordBytes final
{
public:
    NPasswordBytes() = delete;

    // Calls open with the password in UTF-8, and then in the Korean code page if that throws WRONG_PASSWORD.
    [[nodiscard]] static NSourcePtr Try(const QString& password, const std::function<NSourcePtr(const QByteArray&)>& open);
};

}
