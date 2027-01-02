#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QString>

#include "NPackedReader.h"

namespace NoAdZip
{

// A mail or another item of Outlook. Its parts have numbers, which are the same in all files that Outlook writes.
class NOutlookItem final
{
public:
    enum NNumber : quint16
    {
        SUBJECT = 0x0037,
        SENT_TIME = 0x0039,
        HEADERS = 0x007D,
        SENDER_NAME = 0x0C1A,
        SENDER_ADDRESS = 0x0C1F,
        COPY_TO = 0x0E03,
        SENT_TO = 0x0E04,
        RECEIVED_TIME = 0x0E06,
        TEXT = 0x1000,
        PACKED_RTF = 0x1009,
        HTML = 0x1013,
        DISPLAY_NAME = 0x3001,
        ATTACHED_DATA = 0x3701,
        SHORT_NAME = 0x3704,
        ATTACH_METHOD = 0x3705,
        LONG_NAME = 0x3707,
        HTML_PAGE = 0x3FDE,
        TEXT_PAGE = 0x3FFD
    };
    enum NType : quint16
    {
        NUMBER = 0x0003,
        OBJECT = 0x000D,
        BYTE_TEXT = 0x001E,
        WIDE_TEXT = 0x001F,
        TIME = 0x0040,
        BINARY = 0x0102
    };

    // Reads the value with this number and type, or returns an empty array.
    using NRead = std::function<QByteArray(quint16 number, quint16 type)>;

    explicit NOutlookItem(NRead read);

    [[nodiscard]] QString GetText(quint16 number) const;
    // The name of an attached file
    [[nodiscard]] QString GetFileName() const;
    // The lines of the headers. For a mail that was never sent, they are made from its values.
    [[nodiscard]] QString GetHeaders() const;
    // The text as a web page
    [[nodiscard]] QString GetPage() const;
    [[nodiscard]] QByteArray GetRtf() const;
    [[nodiscard]] QDateTime GetTime() const;
    // Adds the texts of a mail. folder: empty, or with a slash at the end
    void AddTexts(NPackedReader& reader, const QString& folder) const;

    // Unpacks the text in the value PACKED_RTF.
    [[nodiscard]] static QByteArray UnpackRtf(const QByteArray& packed);

private:
    [[nodiscard]] unsigned GetCodePage(quint16 number) const;
    [[nodiscard]] QDateTime ReadTime(quint16 number) const;

    NRead read;
};

}
