#pragma once

#include <QByteArray>
#include <QString>

#include "NByteParser.h"

namespace NoAdZip
{

// The header of an image that starts Android: boot, recovery, init_boot, and vendor_boot
struct NBootImage
{
    struct NPart
    {
        QString name;
        quint64 offset = 0;
        quint64 size = 0;
    };
    struct NValue
    {
        QString name;
        quint64 number = 0;
        QString text; // if it is not a number
    };

    static constexpr QLatin1StringView MAGIC{ "ANDROID!" };
    static constexpr QLatin1StringView VENDOR_MAGIC{ "VNDRBOOT" };
    static constexpr quint32 NEW_PAGE_SIZE = 4096; // from version 3 on
    static constexpr quint32 FIRST_NEW_VERSION = 3;
    static constexpr quint64 NAME_SIZE = 16;
    static constexpr quint64 COMMAND_SIZE = 512;
    static constexpr quint64 HASH_SIZE = 32;
    static constexpr quint64 MORE_COMMAND_SIZE = 1024;
    static constexpr quint64 VENDOR_COMMAND_SIZE = 2048;

    quint64 pageSize = 0;
    std::vector<NPart> parts;
    std::vector<NValue> values; // everything else, which is needed to make the image again
};

}
