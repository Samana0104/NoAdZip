#pragma once

#include <QHash>

#include "NFileReader.h"
#include "NPdfCipher.h"
#include "NPdfFilters.h"

namespace NoAdZip
{

struct NPdfObject
{
    NPdfValue value; // the map, if there is a stream
    quint32 number = 0;
    quint32 generation = 0;
    qsizetype dataPos = -1; // of the stream
    qsizetype dataSize = 0;
    bool isPlain = false; // it comes from an encrypted stream, so its texts are not encrypted again

    [[nodiscard]] bool HasStream() const
    {
        return this->dataPos >= 0;
    }
};

// Finds the objects in a PDF file. Several threads can use it.
class NPdfFile final
{
public:
    // Throws ENCRYPTED or WRONG_PASSWORD.
    explicit NPdfFile(const NFileReader& file);

    // The numbers of all objects, in order
    [[nodiscard]] std::vector<quint32> GetNumbers() const;
    [[nodiscard]] const NPdfValue& GetTrailer() const;
    [[nodiscard]] NPdfObject Read(quint32 number) const;
    // The object that a link leads to, or the value itself as an object
    [[nodiscard]] NPdfObject Follow(const NPdfValue& value) const;
    // The value without the link, if it is one
    [[nodiscard]] NPdfValue Resolve(const NPdfValue& value) const;
    // A value in a map without the link
    [[nodiscard]] NPdfValue Get(const NPdfValue& map, QByteArrayView name) const;
    // The same with all links in lists and maps, for small values
    [[nodiscard]] NPdfValue ResolveAll(const NPdfValue& value, int depth = 0) const;

    // The data of a stream
    [[nodiscard]] NPdfData Unpack(const NPdfObject& object) const;
    // The same, or nothing if it ends with a picture format
    [[nodiscard]] QByteArray UnpackAll(const NPdfObject& object) const;

    // A text that people can read, such as a name of a file
    [[nodiscard]] static QString DecodeText(const QByteArray& bytes);

private:
    enum class NPlaceKind : quint8
    {
        FREE,
        IN_FILE,
        IN_STREAM
    };
    struct NPlace
    {
        NPlaceKind kind = NPlaceKind::FREE;
        quint64 pos = 0; // in the file, or the number of the stream
        quint32 generation = 0;
    };
    struct NPacked // the unpacked stream with other objects
    {
        QByteArray data;
        QHash<quint32, qsizetype> places;
    };
    using NPackedPtr = std::shared_ptr<const NPacked>;

    // Reads the tables that list the objects. Returns false if something is wrong with them.
    [[nodiscard]] bool LoadTables();
    [[nodiscard]] bool LoadTable(qsizetype pos, NPdfValue& trailer);
    void LoadPackedTable(const NPdfObject& table);
    // Looks at the whole file instead.
    void Scan();
    void ScanPacked(const std::vector<quint32>& streams);
    void MakeCipher(const NFileReader& file);
    // An object at its place in the file. Returns nothing if it is another one.
    [[nodiscard]] std::optional<NPdfObject> ReadAt(qsizetype pos) const;
    void FindStream(NPdfObject& object, qsizetype pos) const;
    [[nodiscard]] NPdfObject ReadPacked(quint32 stream, quint32 number) const;
    [[nodiscard]] NPackedPtr OpenPacked(quint32 stream) const;
    [[nodiscard]] NPdfValue Decrypt(const NPdfValue& value, quint32 number, quint32 generation) const;

    QByteArray data;
    QHash<quint32, NPlace> places;
    NPdfValue trailer;
    std::optional<NPdfCipher> cipher;
    quint32 cipherObject = 0; // the settings of the encryption, which are not encrypted
    mutable std::mutex packedMutex;
    mutable QHash<quint32, NPackedPtr> packed;
};

using NPdfFilePtr = std::shared_ptr<const NPdfFile>;

}
