#pragma once

#include <QDateTime>
#include <QString>

#include "NByteParser.h"

namespace NoAdZip
{

// Reads what the compiler of Inno Setup made out of the script. Only the parts that are needed to find the files are kept.
// The records have no sizes of their own, so this knows their fields in all versions.
class NInnoScript final
{
public:
    enum class NMethod
    {
        STORED,
        ZLIB,
        BZIP2,
        LZMA,
        LZMA2,
        ZSTD
    };
    // How a password is checked
    struct NPasswordCheck
    {
        QByteArray expected;
        QByteArray salt;
        QByteArray nonce; // empty for the old encryption
        int rounds = 0;
    };
    struct NFile
    {
        QString path;         // starts with a folder such as {app}
        quint32 location = 0; // index
    };
    // Where the data of a file is. Files with the same slice and offset are packed together.
    struct NLocation
    {
        quint32 firstSlice = 0; // a slice is a file such as setup-1.bin
        quint32 lastSlice = 0;
        quint64 chunkStart = 0; // in the slice
        quint64 chunkSize = 0;  // in the file
        quint64 offset = 0;     // in the unpacked chunk
        quint64 size = 0;
        QByteArray hash;
        std::optional<quint32> crc; // old versions have this and no hash
        QDateTime modified;
        bool isCode = false; // the addresses of calls were changed
        bool isEncrypted = false;
        bool isPacked = true;
    };

    // Makes one number out of the parts of a version.
    [[nodiscard]] static constexpr quint32 MakeVersion(quint32 major, quint32 minor, quint32 patch, quint32 revision = 0)
    {
        return major << 24 | minor << 16 | patch << 8 | revision;
    }

    NInnoScript(quint32 version, bool isUnicode);

    void ReadFiles(const QByteArray& block);
    void ReadLocations(const QByteArray& block);

    [[nodiscard]] NMethod GetMethod() const;
    [[nodiscard]] quint32 GetSlicesPerDisk() const;
    [[nodiscard]] const NPasswordCheck& GetPasswordCheck() const;
    [[nodiscard]] const std::vector<NFile>& GetFiles() const;
    [[nodiscard]] const std::vector<NLocation>& GetLocations() const;

private:
    struct NCounts
    {
        quint32 languages = 0;
        quint32 messages = 0;
        quint32 permissions = 0;
        quint32 types = 0;
        quint32 components = 0;
        quint32 tasks = 0;
        quint32 folders = 0;
        quint32 signatures = 0;
        quint32 files = 0;
        quint32 locations = 0;
    };

    [[nodiscard]] bool IsFrom(quint32 major, quint32 minor, quint32 patch, quint32 revision = 0) const;
    // The same number for a field that only some versions have
    [[nodiscard]] static quint64 If(bool isThere, quint64 size);
    [[nodiscard]] NCounts ReadHeader(NByteParser& parser);
    [[nodiscard]] quint64 GetOptionSize() const;
    static void SkipStrings(NByteParser& parser, quint64 count);
    static void SkipRecords(NByteParser& parser, quint32 count, quint64 stringCount, quint64 size);
    [[nodiscard]] QString ReadText(NByteParser& parser) const;
    [[nodiscard]] NMethod ReadMethod(NByteParser& parser) const;

    quint32 version;
    bool isUnicode;
    quint32 locationCount = 0;
    NMethod method = NMethod::STORED;
    quint32 slicesPerDisk = 1;
    NPasswordCheck passwordCheck;
    std::vector<NFile> files;
    std::vector<NLocation> locations;
};

}
