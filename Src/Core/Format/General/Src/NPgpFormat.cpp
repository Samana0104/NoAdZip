#include "NPgpFormat.h"

#include <QFileInfo>

#include "NArchiveError.h"
#include "NBzip2Decoder.h"
#include "NFileSource.h"
#include "NGamePack.h"
#include "NInflateDecoder.h"
#include "NNameDecoder.h"
#include "NPackedReader.h"
#include "NPgpCipher.h"
#include "NPgpPackets.h"
#include "NTimeDecoder.h"

namespace NoAdZip
{

namespace
{

// The file in the message, and where its data starts
struct NContent
{
    NSourcePtr data;
    QByteArray name;
    quint32 modified = 0;
    std::optional<quint64> size;
};

// Messages for mail are written with letters. This returns the bytes.
NFileReaderPtr RemoveArmor(const NFileReaderPtr& file)
{
    constexpr quint64 MAX_SIZE = 1024ULL * 1024 * 1024;
    if(!file->Peek(0, static_cast<size_t>(NPgpFormat::ARMOR.size())).startsWith(NPgpFormat::ARMOR))
    {
        return file;
    }
    if(file->GetSize() > MAX_SIZE)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    const QByteArray text = file->ReadBlock(0, file->GetSize());
    QByteArray letters;
    bool isHeader = true;
    for(qsizetype pos = text.indexOf('\n') + 1; pos > 0 && pos < text.size();)
    {
        const qsizetype end = text.indexOf('\n', pos);
        const QByteArrayView line = QByteArrayView(text).sliced(pos, (end < 0 ? text.size() : end) - pos).trimmed();
        pos = end < 0 ? text.size() : end + 1;
        if(line.startsWith("--") || (line.startsWith('=') && !isHeader)) // the end, or a checksum
        {
            break;
        }
        if(!isHeader)
        {
            letters += line;
        }
        isHeader = isHeader && !line.isEmpty();
    }
    const QByteArray bytes = QByteArray::fromBase64(letters);
    const auto read = [bytes](const quint64 offset, quint8* const out, const size_t size)
    {
        const QByteArrayView part = QByteArrayView(bytes).sliced(static_cast<qsizetype>(std::min(offset, static_cast<quint64>(bytes.size()))));
        const size_t count = std::min(size, static_cast<size_t>(part.size()));
        std::memcpy(out, part.data(), count);
        return count;
    };
    NFileReaderPtr plain = std::make_shared<NFileReader>(file, static_cast<quint64>(bytes.size()), read);
    return plain;
}

// Goes through the packets to the file. Packed packets hold others.
NContent FindContent(NSourcePtr source)
{
    constexpr int MAX_PACKETS = 1000;
    constexpr int MAX_DEPTH = 8;
    NInputPtr input = MakeInput(std::move(source));
    int depth = 0;
    for(int count = 0; count < MAX_PACKETS; count++)
    {
        auto body = std::make_unique<NPgpPackets::NBody>(input);
        if(body->GetKind() == NPgpKind::LITERAL)
        {
            NContent content;
            content.size = body->GetSize();
            const auto read = [&body](const size_t size)
            {
                QByteArray bytes(static_cast<qsizetype>(size), '\0');
                body->ReadExact(reinterpret_cast<quint8*>(bytes.data()), size);
                return bytes;
            };
            const QByteArray head = read(2); // text or bytes, size of the name
            content.name = read(static_cast<quint8>(head[1]));
            for(const char byte : read(sizeof(quint32)))
            {
                content.modified = content.modified << 8 | static_cast<quint8>(byte);
            }
            const quint64 used = static_cast<quint64>(head.size() + content.name.size()) + sizeof(quint32);
            content.size = content.size ? std::optional(*content.size - std::min(*content.size, used)) : std::nullopt;
            content.data = std::move(body);
            return content;
        }
        if(body->GetKind() == NPgpKind::COMPRESSED)
        {
            quint8 method = 0;
            body->ReadExact(&method, 1);
            depth++;
            if(depth > MAX_DEPTH)
            {
                break;
            }
            NSourcePtr plain;
            switch(method)
            {
            case 0:
                plain = std::move(body);
                break;
            case 1:
                plain = std::make_unique<NInflateDecoder>(MakeInput(std::move(body)));
                break;
            case 2:
                plain = NGamePack::OpenZlib(std::move(body));
                break;
            case 3:
                plain = std::make_unique<NBzip2Decoder>(MakeInput(std::move(body)));
                break;
            default:
                ThrowUnsupported(QStringLiteral("OpenPGP compression %1").arg(method));
            }
            input = MakeInput(std::move(plain));
            continue;
        }
        // Signatures and others
        std::array<quint8, 4096> rest;
        while(body->Read(rest.data(), rest.size()) > 0)
        {
        }
    }
    ThrowDamaged();
}

// True if these packets can be a message. Keys and single signatures have the same form.
bool HasMessage(const NFileReader& file)
{
    constexpr int MAX_PACKETS = 16;
    constexpr char FIRST_VERSION = 2;
    constexpr char LAST_VERSION = 6;
    bool hasSession = false;
    quint64 pos = 0;
    for(int count = 0; count < MAX_PACKETS && pos < file.GetSize(); count++)
    {
        const NPgpPacket packet = NPgpPackets::Next(file, pos, 1);
        const NExtent& body = packet.body.front();
        const QByteArray version = file.Peek(body.offset, 1);
        switch(packet.kind)
        {
        case NPgpKind::PUBLIC_KEY_SESSION:
        case NPgpKind::PASSWORD_SESSION:
            hasSession = true;
            if(version.isEmpty() || version[0] < FIRST_VERSION || version[0] > LAST_VERSION)
            {
                return false;
            }
            break;
        case NPgpKind::ENCRYPTED:
        case NPgpKind::SIGNED_ENCRYPTED:
        case NPgpKind::SEALED_ENCRYPTED:
            return true;
        case NPgpKind::LITERAL:
        case NPgpKind::COMPRESSED:
        {
            constexpr char MAX_METHOD = 3;
            const bool isText = packet.kind == NPgpKind::LITERAL && (version == "b" || version == "t" || version == "u" || version == "l");
            const bool isPacked = packet.kind == NPgpKind::COMPRESSED && !version.isEmpty() && version[0] >= 0 && version[0] <= MAX_METHOD;
            return !hasSession && (isText || isPacked);
        }
        case NPgpKind::SIGNATURE:
        case NPgpKind::SIGNATURE_START:
        case NPgpKind::MARKER:
        case NPgpKind::PADDING:
            break;
        default:
            return false;
        }
    }
    return false;
}

}

QStringList NPgpFormat::GetSuffixes() const
{
    return { QStringLiteral("gpg"), QStringLiteral("pgp"), QStringLiteral("asc") };
}

bool NPgpFormat::IsMatch(const NFileReader& file) const
{
    constexpr quint8 IS_PACKET = 0x80;
    const QByteArray head = file.Peek(0, static_cast<size_t>(ARMOR.size()));
    bool isMatch = head == ARMOR;
    if(!isMatch && !head.isEmpty() && (static_cast<quint8>(head[0]) & IS_PACKET) != 0)
    {
        try
        {
            // Packed or plain packets look like many other things, so the name has to fit too.
            const QString suffix = QFileInfo(file.GetPath()).suffix().toLower();
            quint64 pos = 0;
            const NPgpKind kind = NPgpPackets::Next(file, pos, 1).kind;
            const bool isSession = kind == NPgpKind::PASSWORD_SESSION || kind == NPgpKind::PUBLIC_KEY_SESSION;
            isMatch = (isSession || GetSuffixes().contains(suffix) || suffix.isEmpty()) && HasMessage(file);
        }
        catch(const NArchiveError&)
        {
            isMatch = false;
        }
    }
    return isMatch;
}

NArchiveReaderPtr NPgpFormat::Open(const NFileReaderPtr& file) const
{
    constexpr qsizetype MAX_SESSIONS = 64;
    const NFileReaderPtr message = RemoveArmor(file);
    std::function<NSourcePtr()> open;
    std::vector<QByteArray> sessions;
    bool hasPublicKey = false;
    quint64 pos = 0;
    while(!open && pos < message->GetSize())
    {
        const quint64 start = pos;
        const NPgpPacket packet = NPgpPackets::Next(*message, pos);
        switch(packet.kind)
        {
        case NPgpKind::PUBLIC_KEY_SESSION:
            hasPublicKey = true;
            break;
        case NPgpKind::PASSWORD_SESSION:
        {
            constexpr quint64 MAX_SESSION = 1024;
            const NExtent& body = packet.body.front();
            if(sessions.size() < MAX_SESSIONS && body.size <= MAX_SESSION)
            {
                sessions.push_back(message->ReadBlock(body.offset, body.size));
            }
            break;
        }
        case NPgpKind::ENCRYPTED:
        case NPgpKind::SIGNED_ENCRYPTED:
        case NPgpKind::SEALED_ENCRYPTED:
        {
            if(hasPublicKey && sessions.empty())
            {
                ThrowUnsupported(QStringLiteral("OpenPGP: public key"));
            }
            NPgpCipher cipher(file->GetPassword());
            if(sessions.empty())
            {
                // Very old files say nothing about the key: IDEA with MD5
                ThrowUnsupported(QStringLiteral("OpenPGP: IDEA"));
            }
            for(const QByteArray& session : sessions)
            {
                cipher.AddSession(session);
            }
            open = cipher.Open(std::make_shared<NFileReader>(message, packet.body), packet.kind);
            break;
        }
        case NPgpKind::COMPRESSED:
        case NPgpKind::LITERAL:
            open = [message, start]
            {
                NSourcePtr source = std::make_unique<NFileSource>(message, start, message->GetSize() - start);
                return source;
            };
            break;
        default:
            break;
        }
    }
    if(!open)
    {
        ThrowDamaged();
    }

    const NContent content = FindContent(open());
    const QFileInfo info(file->GetPath());
    NArchiveEntry entry;
    const QString name = NNameDecoder::Decode(content.name);
    entry.path = name.isEmpty() || name == QStringLiteral("_CONSOLE") ? info.completeBaseName() : name.section(QLatin1Char('/'), -1);
    entry.path = NGamePack::CleanPath(entry.path);
    entry.size = content.size ? static_cast<qint64>(*content.size) : NArchiveEntry::UNKNOWN_SIZE;
    entry.modified = content.modified != 0 ? NTimeDecoder::FromUnix(content.modified) : info.lastModified();
    entry.isEncrypted = !sessions.empty();
    auto reader = std::make_unique<NPackedReader>();
    reader->AddFile(std::move(entry), content.size, std::nullopt, [open]
                    {
                        NSourcePtr data = FindContent(open()).data;
                        return data;
                    });
    return reader;
}

}
