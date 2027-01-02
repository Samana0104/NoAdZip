#include "NInnoCipher.h"

#include <QCryptographicHash>
#include <QtEndian>

#include "NArchiveError.h"
#include "NFuzzMode.h"
#include "NKeyMaker.h"
#include "NNameDecoder.h"
#include "NRc4.h"
#include "NXChaCha20.h"

namespace NoAdZip
{

namespace
{

// Changes the data with a stream cipher.
template <typename NCipher>
class NStreamCipherSource final : public NByteSource
{
public:
    NStreamCipherSource(NSourcePtr source, NCipher cipher)
        : source(std::move(source))
        , cipher(std::move(cipher))
    {
    }

    [[nodiscard]] size_t Read(quint8* out, size_t size) override
    {
        const size_t count = this->source->Read(out, size);
        this->cipher.Apply(std::span(out, count));
        return count;
    }

private:
    NSourcePtr source;
    NCipher cipher;
};

QByteArray ToUtf16(const QString& text)
{
    QByteArray bytes(text.size() * static_cast<qsizetype>(sizeof(char16_t)), Qt::Uninitialized);
    qToLittleEndian<char16_t>(text.utf16(), text.size(), bytes.data());
    return bytes;
}

}

NInnoCipher::NInnoCipher(NFileReaderPtr file, NInnoScript::NPasswordCheck check, quint32 version, bool isUnicode)
    : file(std::move(file))
    , check(std::move(check))
    , isUnicode(isUnicode)
    , isSha1(version >= NInnoScript::MakeVersion(5, 3, 9))
{
}

NSourcePtr NInnoCipher::Open(NSourcePtr source, quint64 start, quint32 slice)
{
    constexpr size_t SALT_SIZE = 8;
    constexpr size_t SKIPPED_SIZE = 1000; // the first bytes of RC4 are weak
    const QByteArray key = GetKey();
    NSourcePtr result;
    if(!this->check.nonce.isEmpty())
    {
        result = std::make_unique<NStreamCipherSource<NXChaCha20>>(std::move(source), NXChaCha20(key, MakeNonce(start, slice)));
    }
    else
    {
        QByteArray salt(static_cast<qsizetype>(SALT_SIZE), Qt::Uninitialized);
        source->ReadExact(reinterpret_cast<quint8*>(salt.data()), SALT_SIZE);
        NRc4 cipher(QCryptographicHash::hash(salt + key, this->isSha1 ? QCryptographicHash::Sha1 : QCryptographicHash::Md5));
        cipher.Skip(SKIPPED_SIZE);
        result = std::make_unique<NStreamCipherSource<NRc4>>(std::move(source), std::move(cipher));
    }
    return result;
}

QByteArray NInnoCipher::GetKey()
{
    const std::scoped_lock lock(this->mutex);
    if(!this->hasKey)
    {
        const QString password = this->file->GetPassword();
        this->key = this->check.nonce.isEmpty() ? FindOldPassword(password) : MakeNewKey(password);
        this->hasKey = true;
    }
    return this->key;
}

// Old versions use the code page of the computer, which the program does not say.
QByteArray NInnoCipher::FindOldPassword(const QString& password) const
{
    constexpr std::array CODE_PAGES{ NNameDecoder::WESTERN, NNameDecoder::KOREAN, NNameDecoder::JAPANESE, NNameDecoder::CHINESE, NNameDecoder::TRADITIONAL_CHINESE };
    QList<QByteArray> candidates;
    if(this->isUnicode)
    {
        candidates.push_back(ToUtf16(password));
    }
    else
    {
        for(const unsigned codePage : CODE_PAGES)
        {
            candidates.push_back(NNameDecoder::Encode(password, codePage).value_or(password.toUtf8()));
        }
    }
    const auto right = std::ranges::find_if(candidates, [this](const QByteArray& bytes)
                                            {
                                                const QByteArray data = QByteArrayLiteral("PasswordCheckHash") + this->check.salt + bytes;
                                                const bool isRight = QCryptographicHash::hash(data, this->isSha1 ? QCryptographicHash::Sha1 : QCryptographicHash::Md5) == this->check.expected;
                                                return isRight;
                                            });
    if(right == candidates.end())
    {
        throw NArchiveError(NArchiveErrorKind::WRONG_PASSWORD);
    }
    return *right;
}

QByteArray NInnoCipher::MakeNewKey(const QString& password) const
{
    constexpr int MAX_ROUNDS = 20'000'000;
    constexpr quint32 TEST_SLICE = 0xFFFFFFFF;
    if(this->check.rounds <= 0 || this->check.rounds > MAX_ROUNDS)
    {
        ThrowDamaged();
    }
    const QByteArray made = NKeyMaker::MakePbkdf2(QCryptographicHash::Sha256, ToUtf16(password), this->check.salt, IS_FUZZING ? 1 : this->check.rounds, NXChaCha20::KEY_SIZE);
    std::array<quint8, sizeof(quint32)> test{};
    NXChaCha20(made, MakeNonce(0, TEST_SLICE)).Apply(test);
    if(!std::ranges::equal(test, this->check.expected, {}, {}, [](char value)
                           {
                               return static_cast<quint8>(value);
                           }))
    {
        throw NArchiveError(NArchiveErrorKind::WRONG_PASSWORD);
    }
    return made;
}

// Every piece of data has a nonce of its own.
QByteArray NInnoCipher::MakeNonce(quint64 start, quint32 slice) const
{
    if(this->check.nonce.size() != NXChaCha20::NONCE_SIZE)
    {
        ThrowDamaged();
    }
    QByteArray nonce = this->check.nonce;
    char* const sliceField = nonce.data() + sizeof(quint64);
    qToLittleEndian(qFromLittleEndian<quint64>(nonce.constData()) ^ start, nonce.data());
    qToLittleEndian(qFromLittleEndian<quint32>(sliceField) ^ slice, sliceField);
    return nonce;
}

}
