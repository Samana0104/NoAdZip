#pragma once

#include "NFileReader.h"
#include "NInnoCipher.h"
#include "NInnoScript.h"
#include "NPackedReader.h"

namespace NoAdZip
{

// Finds the files in a setup program made with Inno Setup.
class NInnoParser final
{
public:
    struct NPlaces
    {
        quint64 scriptStart = 0;
        quint64 dataStart = 0; // 0 if the files are in other files, such as setup-1.bin
    };

    explicit NInnoParser(NFileReaderPtr file);

    [[nodiscard]] static std::optional<NPlaces> FindData(const NFileReader& file);
    [[nodiscard]] NArchiveReaderPtr Parse();

private:
    // How a part of the script is encrypted. Newer programs say this before the first part.
    struct NEncryption
    {
        bool isAll = false; // also the names
        NInnoScript::NPasswordCheck check;
    };
    // Files that are packed together
    struct NChunk
    {
        quint64 start = 0;
        quint64 size = 0;
        quint64 sliceStart = 0;
        quint32 slice = 0;
        NInnoScript::NMethod method = NInnoScript::NMethod::STORED;
        NInnoCipherPtr cipher; // nullptr if it is not encrypted
    };

    [[nodiscard]] static std::optional<NPlaces> ReadPlaces(const NFileReader& file, quint64 offset);
    void ReadVersion(quint64 offset);
    [[nodiscard]] NEncryption ReadEncryption(quint64 offset) const;
    // Reads one part of the script, and moves offset to the next one.
    [[nodiscard]] QByteArray ReadBlock(quint64& offset, NInnoCipher* cipher, quint32 number) const;
    void AddSlices(const NInnoScript& script) const;
    [[nodiscard]] NArchiveReaderPtr ListFiles(const NInnoScript& script, const NInnoCipherPtr& cipher) const;
    [[nodiscard]] NChunk MakeChunk(const NInnoScript& script, const NInnoScript::NLocation& location, const NInnoCipherPtr& cipher) const;
    [[nodiscard]] static NSourcePtr OpenChunk(const NFileReaderPtr& file, const NChunk& chunk);
    [[nodiscard]] static quint64 GetMemory(const NFileReader& file, const NChunk& chunk);
    [[nodiscard]] static QString MakePath(const QString& name);

    NFileReaderPtr file;
    NPlaces places;
    quint32 version = 0;
    QString versionText;
    bool isUnicode = false;
};

}
