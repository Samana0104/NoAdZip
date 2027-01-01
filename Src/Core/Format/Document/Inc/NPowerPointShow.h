#pragma once

#include "NCompoundParser.h"
#include "NOfficeCipher.h"

namespace NoAdZip
{

// Presentations of PowerPoint 97 to 2003 (.ppt)
class NPowerPointShow final
{
public:
    // A document inside of the presentation, or its macros, as a compound file
    struct NObject
    {
        QByteArray data;
        bool isPacked = false;
        bool isMacros = false;
    };

    // source: the folder with the streams of the presentation. Throws ENCRYPTED or WRONG_PASSWORD.
    NPowerPointShow(const NCompoundStreams& streams, const QString& source);

    // Adds the text of each slide, the sounds, and the pictures.
    void AddFiles(NPackedReader& reader, const QString& folder) const;
    [[nodiscard]] std::vector<NObject> GetObjects() const;
    // Throws DAMAGED.
    [[nodiscard]] static QByteArray Unpack(const NObject& object);

private:
    struct NRecord
    {
        quint16 kind = 0;
        quint16 instance = 0;
        bool isContainer = false;
        QByteArray data;
    };

    [[nodiscard]] static std::vector<NRecord> Split(const QByteArray& data);
    [[nodiscard]] static NRecord ReadHeader(const QByteArray& bytes, quint32& size);
    // The texts of all records inside
    static void CollectTexts(const std::vector<NRecord>& records, QStringList& texts, int depth = 0);
    // Finds where the records are. Saving a presentation can add a new list of them each time.
    void ReadPlaces();
    [[nodiscard]] NRecord ReadPlain(quint64 offset) const;
    // A record by its number. Throws DAMAGED if there is none.
    [[nodiscard]] NRecord ReadNumbered(quint32 number) const;
    void AddSlides(NPackedReader& reader, const QString& folder) const;
    void AddSounds(NPackedReader& reader, const QString& folder, const std::vector<NRecord>& sounds) const;
    [[nodiscard]] NFileReaderPtr DecryptPictures() const;

    NFileReaderPtr user;
    NFileReaderPtr document;
    NFileReaderPtr pictures; // can be nullptr
    std::map<quint32, quint32> places;
    std::optional<NOfficeRecordCipher> cipher;
    std::vector<NRecord> main; // the record about the whole presentation
};

}
