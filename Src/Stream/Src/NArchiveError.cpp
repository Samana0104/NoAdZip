#include "NArchiveError.h"

#include "NDataManager.h"

namespace NoAdZip
{

NArchiveError::NArchiveError(NArchiveErrorKind kind, QString detail)
    : kind(kind)
    , detail(std::move(detail))
{
}

NArchiveErrorKind NArchiveError::GetKind() const
{
    return this->kind;
}

QString NArchiveError::GetDetail() const
{
    return this->detail;
}

QString NArchiveError::GetMessageText() const
{
    QString message;
    switch(this->kind)
    {
    case NArchiveErrorKind::DAMAGED:
        message = Text("error.damaged");
        break;
    case NArchiveErrorKind::CHECKSUM:
        message = Text("error.checksum");
        break;
    case NArchiveErrorKind::UNKNOWN_FORMAT:
        message = Text("error.unsupported", this->detail);
        break;
    case NArchiveErrorKind::UNSUPPORTED:
        message = Text("error.unsupportedMethod", this->detail);
        break;
    case NArchiveErrorKind::ENCRYPTED:
        message = Text("error.encrypted");
        break;
    case NArchiveErrorKind::WRONG_PASSWORD:
        message = Text("error.wrongPassword");
        break;
    case NArchiveErrorKind::KEY_NEEDED:
        message = Text("error.keyNeeded", this->detail);
        break;
    case NArchiveErrorKind::WRONG_KEY:
        message = Text("error.wrongKey", this->detail);
        break;
    case NArchiveErrorKind::READ_FAILED:
        message = Text("error.readFailed", this->detail);
        break;
    case NArchiveErrorKind::WRITE_FAILED:
        message = Text("error.writeFailed", this->detail);
        break;
    case NArchiveErrorKind::UNSAFE_PATH:
        message = Text("error.unsafePath", this->detail);
        break;
    case NArchiveErrorKind::LINK_FAILED:
        message = Text("error.linkFailed", this->detail);
        break;
    case NArchiveErrorKind::MISSING_VOLUME:
        message = Text("error.missingVolume", this->detail);
        break;
    case NArchiveErrorKind::TOO_LARGE:
        message = Text("error.tooLarge");
        break;
    case NArchiveErrorKind::NEEDS_CONTAINER:
        message = Text("error.needsContainer", this->detail);
        break;
    case NArchiveErrorKind::NO_SLOT:
        message = Text("error.noSlot", this->detail);
        break;
    case NArchiveErrorKind::EMPTY_SLOT:
        message = Text("error.emptySlot", this->detail);
        break;
    case NArchiveErrorKind::CANCELED:
        message = Text("status.canceled");
        break;
    }
    return message;
}

QString NArchiveError::GetPackMessageText() const
{
    QString message;
    switch(this->kind)
    {
    case NArchiveErrorKind::DAMAGED:
        message = Text("error.damagedInput");
        break;
    case NArchiveErrorKind::UNSUPPORTED:
        message = Text("error.cannotPack", this->detail);
        break;
    case NArchiveErrorKind::TOO_LARGE:
        message = Text("error.tooLargeToPack");
        break;
    default:
        message = GetMessageText();
        break;
    }
    return message;
}

const char* NArchiveError::what() const noexcept
{
    return "archive error";
}

void ThrowDamaged()
{
    throw NArchiveError(NArchiveErrorKind::DAMAGED);
}

void ThrowUnsupported(const QString& detail)
{
    throw NArchiveError(NArchiveErrorKind::UNSUPPORTED, detail);
}

void ThrowWrongKey(const QString& name)
{
    throw NArchiveError(NArchiveErrorKind::WRONG_KEY, name);
}

}
