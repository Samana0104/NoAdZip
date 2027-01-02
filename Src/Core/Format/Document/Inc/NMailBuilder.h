#pragma once

#include <QByteArray>
#include <QString>

namespace NoAdZip
{

// Makes a mail in the form that all mail programs can open.
class NMailBuilder final
{
public:
    struct NFile
    {
        QString name;
        QByteArray data;
        bool isMail = false;
    };
    struct NMail
    {
        QString headers; // lines
        QString text;
        QString page; // HTML
        QByteArray rtf;
        std::vector<NFile> files;
    };

    NMailBuilder() = delete;

    [[nodiscard]] static QByteArray Build(const NMail& mail);
    // The lines of an old mail that do not describe its parts, and the two that every mail needs. title: for a mail without a subject
    [[nodiscard]] static QByteArray MakeHeaders(const QString& lines, const QString& title);
    // Text with its headers, as one part of a mail
    [[nodiscard]] static QByteArray MakeText(const QString& text, const QByteArray& type);
    // The headers of an attached file. Base64 follows them.
    [[nodiscard]] static QByteArray MakeFileHead(const QString& name, bool hasPlace);
};

}
