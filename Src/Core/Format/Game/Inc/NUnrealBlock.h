#pragma once

#include "NAes.h"
#include "NBlockSource.h"
#include "NByteParser.h"
#include "NFileReader.h"

namespace NoAdZip
{

enum class NUnrealMethod
{
    STORED,
    ZLIB,
    GZIP,
    LZ4,
    ZSTD,
    OODLE,
    UNKNOWN
};

// What both kinds of packs of the Unreal Engine have in common: blocks that are packed and encrypted on their own
class NUnrealBlock final
{
public:
    static constexpr QLatin1StringView KEY_NAME{ "unreal" };
    static constexpr qsizetype KEY_SIZE = 32;
    static constexpr quint64 MAX_SIZE = 64 * 1024 * 1024; // of an unpacked block

    NUnrealBlock() = delete;

    [[nodiscard]] static NUnrealMethod GetMethod(const QByteArray& name);
    // Encrypted data is filled up to whole blocks of the cipher.
    [[nodiscard]] static constexpr quint64 Align(quint64 size)
    {
        return (size + NBlockCipher::BLOCK_SIZE - 1) / NBlockCipher::BLOCK_SIZE * NBlockCipher::BLOCK_SIZE;
    }
    // Each block is encrypted on its own (ECB). size: whole blocks
    static void Decrypt(const NAes& aes, quint8* data, size_t size);
    [[nodiscard]] static NSourcePtr OpenEncrypted(NSourcePtr source, const QByteArray& key);
    // key: empty if the block is not encrypted. size: of the unpacked block
    [[nodiscard]] static NBlockSource::NBlock Unpack(const NFileReaderPtr& file, const NExtent& place, NUnrealMethod method, const QByteArray& key, size_t size);

    // A list starts with a path that ends with a zero. Returns the key that gives such a start. Throws if there is none.
    [[nodiscard]] static QByteArray FindKey(const NFileReader& file, const NExtent& list);
    // A negative size stands for UTF-16.
    [[nodiscard]] static QString ReadText(NByteParser& bytes);
    // The files are mounted at a folder relative to the program, such as "../../../Game/Content/".
    [[nodiscard]] static QString GetFolder(const QString& mountPoint);

private:
    [[nodiscard]] static bool IsListStart(const QByteArray& plain);
};

}
