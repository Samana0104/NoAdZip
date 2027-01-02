#pragma once

#include <QString>

namespace NoAdZip
{

enum class NArchiveErrorKind
{
    DAMAGED,         // the data breaks the rules of the format
    CHECKSUM,        // the data was decoded, but its checksum is wrong
    UNKNOWN_FORMAT,  // not an archive that this app knows
    UNSUPPORTED,     // valid, but uses something this app cannot read
    ENCRYPTED,       // needs a password
    WRONG_PASSWORD,  // or damaged. Some formats cannot tell the difference.
    KEY_NEEDED,      // encrypted with a key of a game or a console. The detail is its name, as in NFileReader::GetKeys.
    WRONG_KEY,       // none of the keys with this name works
    READ_FAILED,     // the archive file cannot be read
    WRITE_FAILED,    // the output file cannot be written
    UNSAFE_PATH,     // the entry would be written outside the target folder
    LINK_FAILED,     // the system does not allow this link
    MISSING_VOLUME,  // a part of a split archive is missing
    TOO_LARGE,       // needs more memory than allowed
    NEEDS_CONTAINER, // the format can only pack a single file
    NO_SLOT,         // a new archive of this format has no place for a file
    EMPTY_SLOT,      // a new archive needs a file that is not there
    CANCELED
};

// Thrown while reading an archive. It never leaves Core: NArchiveHub turns it into a message for the user.
class NArchiveError final : public std::exception
{
public:
    explicit NArchiveError(NArchiveErrorKind kind, QString detail = {});

    [[nodiscard]] NArchiveErrorKind GetKind() const;
    [[nodiscard]] QString GetDetail() const; // a method name or a path, may be empty
    [[nodiscard]] QString GetMessageText() const;
    // The same for an error while a new archive is made, where it is about the files that go in
    [[nodiscard]] QString GetPackMessageText() const;
    [[nodiscard]] const char* what() const noexcept override;

private:
    NArchiveErrorKind kind;
    QString detail;
};

// Kept out of line so that decoder loops stay small
[[noreturn]] void ThrowDamaged();
[[noreturn]] void ThrowUnsupported(const QString& detail);
[[noreturn]] void ThrowWrongKey(const QString& name);

}
