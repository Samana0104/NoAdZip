#pragma once

#include "NCompoundParser.h"

namespace NoAdZip
{

// Documents of the Korean word processor Hangul, version 5 and later (.hwp)
class NHwpDocument final
{
public:
    // source: the folder with the streams of the document
    NHwpDocument(const NCompoundStreams& streams, const QString& source);

    [[nodiscard]] static bool IsMatch(const NFileReader& header);

    // Adds the text, the pictures, and the scripts.
    void AddFiles(NPackedReader& reader, const QString& folder) const;
    // The documents and files inside, as compound files
    [[nodiscard]] QMap<QString, NFileReaderPtr> GetObjects() const;

private:
    struct NRecord
    {
        quint16 kind = 0;
        QByteArray data;
    };

    [[nodiscard]] static std::vector<NRecord> Split(const QByteArray& data);
    [[nodiscard]] static QString ReadParagraph(const QByteArray& data);
    // The text of an equation, or of a control that keeps its letters itself. Empty for others.
    [[nodiscard]] static QString ReadControl(const NRecord& record);
    [[nodiscard]] static QByteArray Unpack(const NFileReaderPtr& stream, bool isPacked);
    // Which of the files inside are not packed in the same way as the document
    void ReadPacking();
    [[nodiscard]] bool IsPacked(const QString& name) const;

    NCompoundStreams streams;
    QString source;
    bool isPacked = false;
    bool isDistribution = false;     // The text is encrypted, and only its start is there as a preview.
    std::map<quint32, bool> packing; // by the number of the file
};

}
