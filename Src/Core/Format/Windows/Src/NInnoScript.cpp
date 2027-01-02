#include "NInnoScript.h"

#include "NArchiveError.h"
#include "NNameDecoder.h"
#include "NTimeDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 VERSION_RANGE = 20; // the versions of Windows that an item is for
constexpr quint64 FLAG_BYTE = 1;      // options, and values out of a short list
constexpr quint64 NUMBER = sizeof(quint32);
constexpr quint64 LONG_NUMBER = sizeof(quint64);
constexpr quint64 HASH_SIZE = 32;

}

NInnoScript::NInnoScript(quint32 version, bool isUnicode)
    : version(version)
    , isUnicode(isUnicode)
{
}

NInnoScript::NMethod NInnoScript::GetMethod() const
{
    return this->method;
}

quint32 NInnoScript::GetSlicesPerDisk() const
{
    return this->slicesPerDisk;
}

const NInnoScript::NPasswordCheck& NInnoScript::GetPasswordCheck() const
{
    return this->passwordCheck;
}

const std::vector<NInnoScript::NFile>& NInnoScript::GetFiles() const
{
    return this->files;
}

const std::vector<NInnoScript::NLocation>& NInnoScript::GetLocations() const
{
    return this->locations;
}

bool NInnoScript::IsFrom(quint32 major, quint32 minor, quint32 patch, quint32 revision) const
{
    const bool isFrom = this->version >= MakeVersion(major, minor, patch, revision);
    return isFrom;
}

quint64 NInnoScript::If(bool isThere, quint64 size)
{
    return isThere ? size : 0;
}

void NInnoScript::SkipStrings(NByteParser& parser, quint64 count)
{
    for(quint64 index = 0; index < count; index++)
    {
        const quint32 size = parser.ReadLe32();
        parser.Skip(size);
    }
}

void NInnoScript::SkipRecords(NByteParser& parser, quint32 count, quint64 stringCount, quint64 size)
{
    for(quint32 index = 0; index < count; index++)
    {
        SkipStrings(parser, stringCount);
        parser.Skip(size);
    }
}

QString NInnoScript::ReadText(NByteParser& parser) const
{
    const quint32 size = parser.ReadLe32();
    const QByteArray bytes = parser.ReadBytes(size);
    const QString text = this->isUnicode ? NNameDecoder::DecodeUtf16(bytes) : NNameDecoder::Decode(bytes);
    return text;
}

NInnoScript::NMethod NInnoScript::ReadMethod(NByteParser& parser) const
{
    constexpr std::array NEW_METHODS{ NMethod::STORED, NMethod::ZLIB, NMethod::BZIP2, NMethod::LZMA, NMethod::LZMA2, NMethod::ZSTD };
    constexpr std::array MIDDLE_METHODS{ NMethod::STORED, NMethod::BZIP2, NMethod::LZMA };
    constexpr std::array OLD_METHODS{ NMethod::ZLIB, NMethod::BZIP2, NMethod::LZMA };
    std::span<const NMethod> methods = NEW_METHODS;
    if(!IsFrom(4, 2, 5))
    {
        methods = OLD_METHODS;
    }
    else if(!IsFrom(4, 2, 6))
    {
        methods = MIDDLE_METHODS;
    }
    const quint8 number = parser.ReadU8();
    if(number >= methods.size())
    {
        ThrowDamaged();
    }
    return methods[number];
}

// The size of the switches in the header. Each of them is one bit.
quint64 NInnoScript::GetOptionSize() const
{
    constexpr quint64 BYTE_BITS = 8;
    constexpr quint64 ALWAYS_COUNT = 29;
    constexpr quint64 NEW_SIZE = 8;
    if(IsFrom(6, 7, 0))
    {
        return NEW_SIZE;
    }
    quint64 count = ALWAYS_COUNT;
    count -= If(!IsFrom(4, 1, 3), 1);                    // size of the picture
    count += If(!IsFrom(4, 1, 2), 1);                    // name of the folder
    count += If(!IsFrom(4, 1, 5), 1);                    // bzip2
    count += If(!IsFrom(5, 3, 3), 2);                    // pages for the folder and the group
    count += If(!IsFrom(5, 3, 8), 1);                    // registry key of the uninstaller
    count += If(!IsFrom(5, 3, 10), 1);                   // uninstaller
    count += If(!IsFrom(5, 6, 1), 1);                    // file types
    count += If(!IsFrom(6, 4, 0, 1), 5);                 // window in the background
    count += If(IsFrom(4, 1, 8), 2);                     // names of the folder and the group
    count += If(IsFrom(4, 2, 2) && !IsFrom(6, 5, 0), 1); // encryption
    count += If(IsFrom(5, 0, 4) && !IsFrom(5, 6, 1), 1); // environment
    count += If(IsFrom(5, 1, 7) && !this->isUnicode, 1); // languages that cannot be shown
    count += If(IsFrom(5, 1, 13), 1);                    // log
    count += If(IsFrom(5, 2, 1), 1);                     // signed uninstaller
    count += If(IsFrom(5, 3, 8), 1);                     // last language
    count += If(IsFrom(5, 3, 9), 1);                     // first page
    count += If(IsFrom(5, 5, 0), 3);                     // closing other programs, network drives
    count += If(IsFrom(5, 5, 7), 1);                     // closing by force
    count += If(IsFrom(6, 0, 0), 3);                     // look of the window, privileges
    count += If(IsFrom(6, 3, 0), 1);                     // log of the uninstaller
    count += If(IsFrom(6, 6, 0), 3);                     // look of the window
    const quint64 size = (count + BYTE_BITS - 1) / BYTE_BITS;
    return size;
}

NInnoScript::NCounts NInnoScript::ReadHeader(NByteParser& parser)
{
    constexpr quint64 STRING_COUNT = 23;
    constexpr quint64 LEAD_BYTES = 32;           // the first bytes of letters that have two
    constexpr quint64 OTHER_COUNTS = 7 * NUMBER; // icons, registry keys, and so on
    constexpr quint64 SALT_SIZE = 8;
    constexpr quint64 NEW_SALT_SIZE = 16;
    constexpr quint64 NONCE_SIZE = 24;
    constexpr quint64 TEST_SIZE = 4;
    constexpr quint64 MD5_SIZE = 16;
    constexpr quint64 SHA1_SIZE = 20;

    quint64 stringCount = STRING_COUNT;
    stringCount += If(IsFrom(4, 2, 4), 4) + If(IsFrom(5, 1, 13), 1) + If(IsFrom(5, 2, 1) && !IsFrom(5, 3, 10), 1) + If(IsFrom(5, 3, 8), 1);
    stringCount += If(IsFrom(5, 3, 10), 1) + If(IsFrom(5, 5, 0), 1) + If(IsFrom(5, 5, 6), 1) + If(IsFrom(5, 6, 1), 2) + If(IsFrom(6, 3, 0), 2);
    stringCount += If(IsFrom(6, 4, 2), 1) + If(IsFrom(6, 5, 0), 1) + If(IsFrom(6, 7, 0), 5);
    stringCount -= If(IsFrom(7, 1, 1), 1);
    SkipStrings(parser, stringCount);
    parser.Skip(If(!this->isUnicode, LEAD_BYTES));

    NCounts counts;
    counts.languages = parser.ReadLe32();
    counts.messages = IsFrom(4, 2, 1) ? parser.ReadLe32() : 0;
    counts.permissions = IsFrom(4, 1, 0) ? parser.ReadLe32() : 0;
    counts.types = parser.ReadLe32();
    counts.components = parser.ReadLe32();
    counts.tasks = parser.ReadLe32();
    counts.folders = parser.ReadLe32();
    counts.signatures = IsFrom(6, 5, 0) ? parser.ReadLe32() : 0;
    counts.files = parser.ReadLe32();
    counts.locations = parser.ReadLe32();
    parser.Skip(OTHER_COUNTS + If(IsFrom(7, 0, 0), NUMBER) + VERSION_RANGE);

    // Colors, and the size of the window
    parser.Skip(If(!IsFrom(6, 4, 0, 1), 2 * NUMBER) + If(!IsFrom(5, 5, 7), NUMBER) + If(!IsFrom(5, 0, 4), NUMBER));
    parser.Skip(If(IsFrom(6, 0, 0), FLAG_BYTE + 2 * NUMBER) + If(IsFrom(5, 5, 7), FLAG_BYTE));
    parser.Skip(If(IsFrom(6, 5, 2), 2 * NUMBER) + If(IsFrom(6, 6, 0), 2 * NUMBER) + If(IsFrom(6, 6, 1), FLAG_BYTE) + If(IsFrom(6, 7, 0), 2 * NUMBER + 2 * FLAG_BYTE));

    if(IsFrom(6, 4, 0) && !IsFrom(6, 5, 0))
    {
        this->passwordCheck.expected = parser.ReadBytes(TEST_SIZE);
        this->passwordCheck.salt = parser.ReadBytes(NEW_SALT_SIZE);
        this->passwordCheck.rounds = static_cast<int>(parser.ReadLe32());
        this->passwordCheck.nonce = parser.ReadBytes(NONCE_SIZE);
    }
    else if(!IsFrom(6, 4, 0))
    {
        const quint64 oldSize = IsFrom(4, 2, 0) ? MD5_SIZE : TEST_SIZE;
        this->passwordCheck.expected = parser.ReadBytes(IsFrom(5, 3, 9) ? SHA1_SIZE : oldSize);
        this->passwordCheck.salt = parser.ReadBytes(If(IsFrom(4, 2, 2), SALT_SIZE));
    }
    parser.Skip(LONG_NUMBER); // extra space on the disk
    this->slicesPerDisk = parser.ReadLe32();
    parser.Skip(If(!IsFrom(5, 0, 0), 2 * FLAG_BYTE) + 3 * FLAG_BYTE + If(IsFrom(5, 7, 0), FLAG_BYTE) + 2 * FLAG_BYTE);
    this->method = IsFrom(4, 1, 5) ? ReadMethod(parser) : NMethod::ZLIB;
    parser.Skip(If(IsFrom(5, 1, 0) && !IsFrom(6, 3, 0), 2 * FLAG_BYTE) + If(IsFrom(5, 2, 1) && !IsFrom(5, 3, 10), 2 * NUMBER) + If(IsFrom(5, 3, 3), 2 * FLAG_BYTE));
    parser.Skip(IsFrom(5, 5, 0) ? LONG_NUMBER : If(IsFrom(5, 3, 6), NUMBER));
    const QByteArray options = parser.ReadBytes(GetOptionSize());
    if(!IsFrom(4, 1, 5))
    {
        constexpr int BYTE_BITS = 8;
        const int bit = IsFrom(4, 1, 2) ? 31 : 32;
        this->method = (options.at(bit / BYTE_BITS) >> bit % BYTE_BITS & 1) != 0 ? NMethod::BZIP2 : NMethod::ZLIB;
    }
    return counts;
}

void NInnoScript::ReadFiles(const QByteArray& block)
{
    constexpr quint64 PERMISSION = sizeof(quint16); // an index
    constexpr quint64 FILE_OPTIONS = 4;
    constexpr quint64 NEW_FILE_OPTIONS = 8;
    constexpr quint32 NO_LOCATION = 0xFFFFFFFF;
    NByteParser parser(block);
    const NCounts counts = ReadHeader(parser);
    this->locationCount = counts.locations;

    const bool hasNewFonts = IsFrom(6, 6, 0);
    const bool hasCodePage = IsFrom(4, 2, 2) && (!this->isUnicode || !IsFrom(5, 3, 0));
    const quint64 oldLanguageSize = 5 * NUMBER + If(!IsFrom(4, 1, 0), NUMBER) + If(hasCodePage, NUMBER) + If(IsFrom(5, 2, 3), FLAG_BYTE);
    SkipRecords(parser, counts.languages, hasNewFonts ? 8 : 10, hasNewFonts ? sizeof(quint16) + 4 * NUMBER + FLAG_BYTE : oldLanguageSize);
    SkipRecords(parser, counts.messages, 2, NUMBER);
    SkipRecords(parser, counts.permissions, 1, 0);
    SkipRecords(parser, counts.types, 4, VERSION_RANGE + 2 * FLAG_BYTE + LONG_NUMBER);
    const quint64 levelSize = IsFrom(6, 7, 0) ? FLAG_BYTE : NUMBER;
    SkipRecords(parser, counts.components, 5, LONG_NUMBER + levelSize + FLAG_BYTE + VERSION_RANGE + FLAG_BYTE + LONG_NUMBER);
    SkipRecords(parser, counts.tasks, 6, levelSize + FLAG_BYTE + VERSION_RANGE + FLAG_BYTE);
    const quint64 permissionSize = If(IsFrom(4, 1, 0), PERMISSION);
    const quint64 conditionCount = 4 + If(IsFrom(4, 1, 0), 2);
    SkipRecords(parser, counts.folders, 1 + conditionCount + If(IsFrom(4, 0, 11) && !IsFrom(4, 1, 0), 1), NUMBER + VERSION_RANGE + permissionSize + FLAG_BYTE);
    SkipRecords(parser, counts.signatures, 3, 0);

    const quint64 stringCount = 1 + conditionCount + If(IsFrom(5, 2, 5), 1) + If(IsFrom(6, 5, 0), 6); // after the two names
    const quint64 optionSize = IsFrom(6, 7, 0) ? NEW_FILE_OPTIONS : FILE_OPTIONS + If(IsFrom(6, 5, 0), FLAG_BYTE);
    for(quint32 index = 0; index < counts.files; index++)
    {
        SkipStrings(parser, 1); // where the file came from, only for files that are not in the setup program
        NFile file;
        file.path = ReadText(parser);
        SkipStrings(parser, stringCount);
        parser.Skip(If(IsFrom(6, 5, 0), HASH_SIZE + FLAG_BYTE) + VERSION_RANGE);
        file.location = parser.ReadLe32();
        parser.Skip(NUMBER + LONG_NUMBER + permissionSize + If(IsFrom(7, 0, 0), FLAG_BYTE) + optionSize + FLAG_BYTE);
        if(file.location == NO_LOCATION)
        {
            continue;
        }
        if(file.location >= this->locationCount)
        {
            ThrowDamaged();
        }
        this->files.push_back(std::move(file));
    }
}

void NInnoScript::ReadLocations(const QByteArray& block)
{
    constexpr quint64 MD5_SIZE = 16;
    constexpr quint64 SHA1_SIZE = 20;
    enum NFlag : quint32
    {
        IS_UTC = 1 << 2,
        IS_CODE = 1 << 4,
        IS_ENCRYPTED = 1 << 6,
        IS_PACKED = 1 << 7,
        IS_UTC_NEW = 1 << 1,
        IS_CODE_NEW = 1 << 2,
        IS_ENCRYPTED_NEW = 1 << 3,
        IS_PACKED_NEW = 1 << 4
    };
    const bool isNew = IsFrom(6, 4, 3);
    NByteParser parser(block);
    for(quint32 index = 0; index < this->locationCount; index++)
    {
        NLocation location;
        location.firstSlice = parser.ReadLe32();
        location.lastSlice = parser.ReadLe32();
        location.chunkStart = IsFrom(6, 5, 2) ? parser.ReadLe64() : parser.ReadLe32();
        location.offset = parser.ReadLe64();
        location.size = parser.ReadLe64();
        location.chunkSize = parser.ReadLe64();
        if(IsFrom(4, 2, 0))
        {
            const quint64 oldSize = IsFrom(5, 3, 9) ? SHA1_SIZE : MD5_SIZE;
            location.hash = parser.ReadBytes(IsFrom(6, 4, 0) ? HASH_SIZE : oldSize);
        }
        else
        {
            location.crc = parser.ReadLe32();
        }
        location.modified = NTimeDecoder::FromFileTime(parser.ReadLe64());
        parser.Skip(2 * NUMBER); // version of the file
        const bool hasManyFlags = IsFrom(5, 1, 13) && !isNew;
        const quint32 flags = hasManyFlags ? parser.ReadLe16() : parser.ReadU8();
        parser.Skip(If(IsFrom(6, 3, 0) && !isNew, FLAG_BYTE));
        location.isCode = (flags & (isNew ? IS_CODE_NEW : IS_CODE)) != 0;
        location.isEncrypted = (flags & (isNew ? IS_ENCRYPTED_NEW : IS_ENCRYPTED)) != 0;
        location.isPacked = !IsFrom(4, 2, 5) || (flags & (isNew ? IS_PACKED_NEW : IS_PACKED)) != 0;
        if((flags & (isNew ? IS_UTC_NEW : IS_UTC)) == 0 && location.modified.isValid())
        {
            location.modified = QDateTime(location.modified.date(), location.modified.time()); // the clock of the one who made it
        }
        if(location.lastSlice < location.firstSlice || location.offset > std::numeric_limits<quint64>::max() - location.size || location.size > std::numeric_limits<qint64>::max())
        {
            ThrowDamaged();
        }
        this->locations.push_back(std::move(location));
    }
}

}
