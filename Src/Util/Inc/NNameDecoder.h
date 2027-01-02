#pragma once

#include <QByteArray>
#include <QString>

namespace NoAdZip
{

// Many archives do not say how their file names are encoded. This finds an encoding that fits.
class NNameDecoder final
{
public:
    static constexpr unsigned KOREAN = 949;
    static constexpr unsigned JAPANESE = 932;
    static constexpr unsigned CHINESE = 936;
    static constexpr unsigned TRADITIONAL_CHINESE = 950;
    static constexpr unsigned MS_DOS = 437;
    static constexpr unsigned WESTERN = 1252;
    static constexpr unsigned MAC = 10000; // the western letters of old Macs

    NNameDecoder() = delete;

    // Tries UTF-8, then the given code page, then the double-byte code page of the system, then Korean, Japanese,
    // and Chinese. If nothing fits, the name is in a code page with one byte for each letter.
    // preferred is 0 if the archive gives no hint.
    [[nodiscard]] static QString Decode(const QByteArray& name, unsigned preferred = 0, unsigned singleByte = WESTERN);
    // UTF-16 with the lowest byte first
    [[nodiscard]] static QString DecodeUtf16(const QByteArray& name);
    // Uses only this code page. Returns nullopt if the bytes are not valid in it.
    [[nodiscard]] static std::optional<QString> Convert(const QByteArray& name, unsigned codePage);
    // The other direction. Returns nullopt if a letter does not exist in the code page.
    [[nodiscard]] static std::optional<QByteArray> Encode(const QString& text, unsigned codePage);
};

}
