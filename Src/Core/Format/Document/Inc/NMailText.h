#pragma once

#include <QByteArray>
#include <QString>

namespace NoAdZip
{

// Mails were made for 7-bit text. This turns their encodings into normal data and back.
class NMailText final
{
public:
    NMailText() = delete;

    // charset: a name such as "euc-kr". Unknown names are guessed.
    [[nodiscard]] static QString Decode(const QByteArray& bytes, const QByteArray& charset);
    // One line of a header, with parts such as =?utf-8?B?...?=
    [[nodiscard]] static QString DecodeHeader(const QByteArray& line);
    [[nodiscard]] static QByteArray EncodeHeader(const QString& text);
    // encoding: of the header Content-Transfer-Encoding
    [[nodiscard]] static QByteArray DecodeTransfer(const QByteArray& data, const QByteArray& encoding);
    // Base64 in lines
    [[nodiscard]] static QByteArray EncodeLines(const QByteArray& data);
    // "%41b" to "Ab"
    [[nodiscard]] static QByteArray DecodeQuoted(const QByteArray& data, char mark);

private:
    [[nodiscard]] static QByteArray JisToShiftJis(const QByteArray& bytes);
};

}
