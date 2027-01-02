#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QFile>
#include <QString>

#include "NKeyRing.h"

namespace NoAdZip
{

class NFileReader;
using NFileReaderPtr = std::shared_ptr<NFileReader>;

// A piece of the archive file
struct NExtent
{
    quint64 offset = 0;
    quint64 size = 0;
};

// Reads any part of the archive file. Safe to use from several threads.
// The parts of a split archive are joined, so formats see one file.
class NFileReader final
{
public:
    // Opens the file. "name.001" also joins "name.002" and so on, and "name.002" opens "name.001".
    // isCanceled may be nullptr.
    explicit NFileReader(const QString& path, const std::atomic_bool* isCanceled = nullptr);
    // A file that is stored unpacked inside another one
    NFileReader(NFileReaderPtr container, const std::vector<NExtent>& extents);
    // Data that is made from the container, such as the disk in a packed image. read works like ReadAt, also on several threads.
    using NReadAt = std::function<size_t(quint64 offset, quint8* out, size_t size)>;
    NFileReader(NFileReaderPtr container, quint64 size, NReadAt read);
    NFileReader(const NFileReader&) = delete;
    NFileReader& operator=(const NFileReader&) = delete;

    // Appends another file, without its first headSize and last tailSize bytes. Call this only while opening the archive.
    void AddPart(const QString& path, quint64 headSize = 0, quint64 tailSize = 0);
    // Drops all parts, to add them again in another order.
    void Clear();
    // Drops the last bytes of the joined file, such as the trailer of a part that is followed by another one.
    void CutTail(quint64 size);

    // The password for the data in the archive. Set it before opening the archive.
    void SetPassword(const QString& newPassword);
    // Throws ENCRYPTED if there is none.
    [[nodiscard]] QString GetPassword() const;

    // Keys for games and consoles. Set them before opening the archive.
    void SetKeys(const NKeyRing& newKeys);
    // The keys with this name. "3ds/generator" stands for a key of a set that only works together. For other names, a password
    // that is written like a key counts too. Throws KEY_NEEDED if there are none.
    [[nodiscard]] QList<QByteArray> GetKeys(const QString& name) const;
    // The same, but only keys of this size
    [[nodiscard]] QList<QByteArray> GetKeys(const QString& name, qsizetype size) const;

    // Closes the files, so that other programs can move or delete them. The next read opens them again.
    void Release() const;

    [[nodiscard]] QString GetPath() const; // path of the first part, or empty for data that is only in memory
    [[nodiscard]] quint64 GetSize() const; // size of all parts
    [[nodiscard]] size_t GetPartCount() const;
    // Where a part starts in the joined file. Throws DAMAGED if there is no such part.
    [[nodiscard]] quint64 GetPartStart(size_t part) const;
    [[nodiscard]] quint64 GetReadBytes() const; // bytes read so far, for progress
    void ResetReadBytes() const;

    // Returns the number of bytes read, which is less than size only at the end of the file.
    [[nodiscard]] size_t ReadAt(quint64 offset, quint8* out, size_t size) const;
    // Returns up to size bytes.
    [[nodiscard]] QByteArray Peek(quint64 offset, size_t size) const;
    // Throws DAMAGED if there are fewer than size bytes.
    [[nodiscard]] QByteArray ReadBlock(quint64 offset, quint64 size) const;

private:
    struct NPart
    {
        std::unique_ptr<QFile> file;
        QDateTime modified;
        quint64 fileSize = 0;
        quint64 start = 0; // position in the joined file
        quint64 size = 0;
        quint64 headSize = 0;
    };

    struct NPiece
    {
        quint64 start = 0; // position in this file
        NExtent extent;    // in the container
    };

    [[nodiscard]] size_t ReadPieces(quint64 offset, quint8* out, size_t size) const;
    // Opens the file again after Release. Throws READ_FAILED if it has changed since then.
    static void Reopen(const NPart& part);

    NFileReaderPtr container; // nullptr for a file on the disk
    std::vector<NPiece> pieces;
    NReadAt read; // empty if the pieces are used
    std::vector<NPart> parts;
    QString password;
    NKeyRing keys;
    quint64 totalSize = 0;
    const std::atomic_bool* isCanceled = nullptr;
    mutable std::mutex fileMutex;
    mutable std::atomic<quint64> readBytes = 0;
};

}
