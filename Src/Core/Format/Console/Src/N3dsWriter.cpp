#include "N3dsWriter.h"

#include <QCryptographicHash>

#include "N3dsProgram.h"
#include "NArchiveError.h"
#include "NByteBuilder.h"
#include "NHashSink.h"
#include "NPackField.h"
#include "NRomFsBuilder.h"

namespace NoAdZip
{

namespace
{

constexpr QLatin1StringView CARTRIDGE{ "cci" };
constexpr QLatin1StringView DOWNLOAD{ "cia" };
constexpr QLatin1StringView PROGRAM_ONLY{ "cxi" };
constexpr QLatin1StringView HOMEBREW{ "3dsx" };
constexpr QLatin1StringView HEADER{ "cartridgeHeader" };
constexpr QLatin1StringView PROGRAM{ "program" };
constexpr QLatin1StringView ICON{ "icon" };
constexpr QLatin1StringView FIRST_DOWNLOAD{ "content-0000" };
constexpr QLatin1StringView CARTRIDGE_GAME{ "game" };
constexpr std::array CARTRIDGE_FOLDERS{ "manual", "download-play", "partition-3", "partition-4", "partition-5", "update-new-3ds", "update" };

struct NNumbered
{
    quint16 number = 0;
    N3dsProgram::NContent content;
};

// The folder that our reader makes for the program if there is more than that in the file
[[nodiscard]] QString GetMainFolder(const QString& suffix)
{
    QString folder;
    if(suffix == CARTRIDGE)
    {
        folder = CARTRIDGE_GAME;
    }
    else if(suffix == DOWNLOAD)
    {
        folder = FIRST_DOWNLOAD;
    }
    return folder;
}

// Other contents have a folder with a number that is part of the format.
[[nodiscard]] std::vector<std::pair<quint16, QString>> FindFolders(const NPackJob& job)
{
    constexpr QLatin1StringView START{ "content-" };
    std::map<quint16, QString> folders;
    for(const NPackItem& item : job.items)
    {
        const QString folder = item.path.section(QLatin1Char('/'), 0, 0);
        if(!item.path.endsWith(QLatin1StringView("/header.bin")) || item.path.count(QLatin1Char('/')) != 1)
        {
            continue;
        }
        const auto found = std::ranges::find(CARTRIDGE_FOLDERS, folder);
        bool isNumber = false;
        const quint16 number = folder.sliced(std::min(folder.size(), START.size())).toUShort(&isNumber);
        if(job.suffix == CARTRIDGE && found != CARTRIDGE_FOLDERS.end())
        {
            folders.emplace(static_cast<quint16>(found - CARTRIDGE_FOLDERS.begin() + 1), folder);
        }
        else if(job.suffix == DOWNLOAD && folder.startsWith(START) && isNumber && number > 0)
        {
            folders.emplace(number, folder);
        }
    }
    return { folders.begin(), folders.end() };
}

[[nodiscard]] std::vector<NNumbered> MakeContents(const NPackJob& job, const NPackInput& input)
{
    const std::vector<std::pair<quint16, QString>> folders = FindFolders(job);
    QStringList names;
    for(const auto& [number, folder] : folders)
    {
        names.push_back(folder);
    }
    std::vector<NNumbered> contents;
    contents.push_back({ 0, N3dsProgram::Make(N3dsProgram::GetParts(job, GetMainFolder(job.suffix), names), input) });
    for(const auto& [number, folder] : folders)
    {
        contents.push_back({ number, N3dsProgram::Make(N3dsProgram::GetFolderParts(job, folder), input) });
    }
    return contents;
}

void WriteCartridge(const std::vector<NNumbered>& contents, const NPackInput& input, NFileWriter& out)
{
    constexpr quint64 HEADER_SIZE = 0x4000;
    constexpr qsizetype SIZE_FIELD = 0x104;
    constexpr qsizetype ID_FIELD = 0x108;
    constexpr qsizetype PARTITIONS_FIELD = 0x120;
    constexpr qsizetype EXTENDED_HASH_FIELD = 0x160;
    constexpr qsizetype PLATFORM_FIELD = 0x18C;
    constexpr qsizetype KIND_FIELD = 0x18D;
    constexpr qsizetype IDS_FIELD = 0x190;
    constexpr qsizetype USED_FIELD = 0x300;
    constexpr qsizetype FIRST_HEADER_FIELD = 0x1100; // a copy of the header of the program, without its signature
    constexpr qsizetype HASH_FIELD = 0x160;
    constexpr qsizetype HASH_SIZE = 32;
    constexpr quint64 SMALLEST_CARTRIDGE = 128 * 1024 * 1024;
    constexpr quint64 ALIGNMENT = 0x1000;
    const N3dsProgram::NContent& game = contents.front().content;
    QByteArray header(static_cast<qsizetype>(HEADER_SIZE), '\0');
    const auto setNumber = [&header](qsizetype position, auto value)
    {
        qToLittleEndian(value, header.data() + position);
    };
    quint64 position = HEADER_SIZE;
    for(const NNumbered& part : contents)
    {
        const qsizetype field = PARTITIONS_FIELD + part.number * qsizetype{ 8 };
        setNumber(field, NPackField::Fit<quint32>(position / N3dsProgram::UNIT));
        setNumber(field + 4, NPackField::Fit<quint32>(part.content.layout.GetSize() / N3dsProgram::UNIT));
        setNumber(IDS_FIELD + part.number * qsizetype{ 8 }, part.content.programId);
        position = (position + part.content.layout.GetSize() + ALIGNMENT - 1) / ALIGNMENT * ALIGNMENT;
    }
    header.replace(N3dsProgram::MAGIC_FIELD, 4, QByteArrayLiteral("NCSD"));
    setNumber(SIZE_FIELD, NPackField::Fit<quint32>(std::bit_ceil(std::max(position, SMALLEST_CARTRIDGE)) / N3dsProgram::UNIT));
    setNumber(ID_FIELD, game.programId);
    header.replace(EXTENDED_HASH_FIELD, HASH_SIZE, game.header.sliced(HASH_FIELD, HASH_SIZE));
    setNumber(PLATFORM_FIELD, quint8{ 1 });
    setNumber(KIND_FIELD, quint8{ 1 });
    setNumber(USED_FIELD, NPackField::Fit<quint32>(position));
    header.replace(FIRST_HEADER_FIELD, game.header.size() - N3dsProgram::MAGIC_FIELD, game.header.sliced(N3dsProgram::MAGIC_FIELD));

    NPackLayout cartridge;
    cartridge.AddData(header);
    for(const NNumbered& part : contents)
    {
        cartridge.AddLayout(part.content.layout);
        cartridge.Align(ALIGNMENT);
    }
    cartridge.Write(input, out);
}

// Certificates, a ticket, and a list of the contents. Only Nintendo could sign them, so the signatures are empty.
class NDownloadWriter final
{
public:
    explicit NDownloadWriter(const std::vector<NNumbered>& contents)
        : contents(contents)
    {
    }

    void Write(const NPackInput& input, NFileWriter& out) const
    {
        constexpr quint64 ALIGNMENT = 64;
        constexpr quint32 HEADER_SIZE = 0x2020;
        constexpr qsizetype FLAGS_SIZE = 0x2000;
        const QByteArray certificates = MakeCertificates();
        const QByteArray ticket = MakeTicket();
        const qsizetype listSize = MakeList({}).size();
        const QByteArray info = MakeInfo();

        QByteArray included(FLAGS_SIZE, '\0');
        quint64 contentSize = 0;
        for(const NNumbered& part : this->contents)
        {
            const int bit = 7 - part.number % 8;
            included[part.number / 8] = static_cast<char>(included.at(part.number / 8) | 1 << bit);
            contentSize += part.content.layout.GetSize(); // always a multiple of the alignment
        }
        NByteBuilder header;
        header.AddLe(HEADER_SIZE);
        header.AddLe(quint32{ 0 }); // kind and version
        header.AddLe(static_cast<quint32>(certificates.size()));
        header.AddLe(static_cast<quint32>(ticket.size()));
        header.AddLe(static_cast<quint32>(listSize));
        header.AddLe(static_cast<quint32>(info.size()));
        header.AddLe(contentSize);
        header.AddBytes(included);

        NPackLayout start;
        start.AddData(header.GetBytes());
        start.Align(ALIGNMENT);
        start.AddData(certificates);
        start.Align(ALIGNMENT);
        start.AddData(ticket);
        start.Align(ALIGNMENT);
        const quint64 listStart = start.GetSize();
        start.AddZeros(static_cast<quint64>(listSize));
        start.Align(ALIGNMENT);
        start.Write(input, out);
        std::vector<QByteArray> hashes;
        for(const NNumbered& part : this->contents)
        {
            NHashSink sink(out, QCryptographicHash::Sha256);
            part.content.layout.Write(input, sink);
            hashes.push_back(sink.GetHash());
        }
        NByteBuilder end;
        end.AddBytes(info);
        end.Pad(ALIGNMENT);
        out.Write(end.GetBytes());
        NByteBuilder list;
        list.AddBytes(MakeList(hashes));
        out.WriteAt(listStart, list.GetBytes());
    }

private:
    static constexpr quint32 SIGNATURE_RSA_2048 = 0x10004;
    static constexpr quint32 SIGNATURE_RSA_4096 = 0x10003;
    static constexpr qsizetype ISSUER_SIZE = 0x40;
    static constexpr QLatin1StringView AUTHORITY{ "Root-CA00000003" };
    static constexpr QLatin1StringView TICKET_SIGNER{ "XS0000000c" };
    static constexpr QLatin1StringView LIST_SIGNER{ "CP0000000b" };

    [[nodiscard]] static QByteArray ToBytes(const NByteBuilder& data)
    {
        return QByteArray(reinterpret_cast<const char*>(data.GetBytes().data()), static_cast<qsizetype>(data.GetBytes().size()));
    }

    static void AddZeros(NByteBuilder& out, qsizetype size)
    {
        out.AddBytes(QByteArray(size, '\0'));
    }

    static void AddSignature(NByteBuilder& out, quint32 kind)
    {
        constexpr qsizetype LONG_SIZE = 0x23C; // with what fills it up
        constexpr qsizetype SHORT_SIZE = 0x13C;
        out.AddBe(kind);
        AddZeros(out, kind == SIGNATURE_RSA_4096 ? LONG_SIZE : SHORT_SIZE);
    }

    static void AddIssuer(NByteBuilder& out, const QString& signer)
    {
        const QString issuer = signer.isEmpty() ? QString(AUTHORITY) : QStringLiteral("%1-%2").arg(AUTHORITY, signer);
        out.AddBytes(NPackField::Pad(issuer.toLatin1(), ISSUER_SIZE));
    }

    [[nodiscard]] static QByteArray MakeCertificates()
    {
        constexpr quint32 KEY_RSA_2048 = 1;
        constexpr qsizetype KEY_SIZE = 0x138; // with what fills it up
        struct NCertificate
        {
            quint32 signature;
            QLatin1StringView issuer;
            QLatin1StringView name;
        };
        constexpr std::array CERTIFICATES{
            NCertificate{ SIGNATURE_RSA_4096, QLatin1StringView("Root"), QLatin1StringView("CA00000003") },
            NCertificate{ SIGNATURE_RSA_2048, AUTHORITY, TICKET_SIGNER },
            NCertificate{ SIGNATURE_RSA_2048, AUTHORITY, LIST_SIGNER },
        };
        NByteBuilder out;
        for(const NCertificate& certificate : CERTIFICATES)
        {
            AddSignature(out, certificate.signature);
            out.AddBytes(NPackField::Pad(QString(certificate.issuer).toLatin1(), ISSUER_SIZE));
            out.AddBe(KEY_RSA_2048);
            out.AddBytes(NPackField::Pad(QString(certificate.name).toLatin1(), ISSUER_SIZE));
            out.AddBe(quint32{ 0 }); // the time limit
            AddZeros(out, KEY_SIZE);
        }
        const QByteArray bytes = ToBytes(out);
        return bytes;
    }

    [[nodiscard]] QByteArray MakeTicket() const
    {
        constexpr qsizetype PUBLIC_KEY_SIZE = 0x3C;
        constexpr qsizetype UNTIL_TITLE = 0x9C - 0x7D;
        constexpr qsizetype UNTIL_RIGHTS = 0x164 - 0xA4;
        constexpr qsizetype RIGHTS_SIZE = 0x80;
        NByteBuilder out;
        AddSignature(out, SIGNATURE_RSA_2048);
        AddIssuer(out, TICKET_SIGNER);
        AddZeros(out, PUBLIC_KEY_SIZE);
        out.AddU8(1); // version
        AddZeros(out, UNTIL_TITLE);
        out.AddBe(this->contents.front().content.programId);
        AddZeros(out, UNTIL_RIGHTS);
        // A table that allows all contents
        out.AddBytes(QByteArray::fromHex("00010014000000ac000000140001001400000000000000280000000100000084000000840003000000000000"));
        out.AddBytes(QByteArray(RIGHTS_SIZE, '\xFF'));
        const QByteArray bytes = ToBytes(out);
        return bytes;
    }

    // hashes: of the contents, or empty to get the size of the list
    [[nodiscard]] QByteArray MakeList(const std::vector<QByteArray>& hashes) const
    {
        constexpr qsizetype HASH_SIZE = 32;
        constexpr qsizetype SUMMARY_SIZE = 64 * 0x24;
        constexpr quint32 KIND = 0x40;
        constexpr qsizetype SAVE_FIELD = 0x1C0; // of the extended header
        NByteBuilder records;
        for(size_t index = 0; index < this->contents.size(); index++)
        {
            records.AddBe(static_cast<quint32>(index));
            records.AddBe(this->contents[index].number);
            records.AddBe(quint16{ 0 }); // not encrypted
            records.AddBe(this->contents[index].content.layout.GetSize());
            records.AddBytes(index < hashes.size() ? hashes[index] : QByteArray(HASH_SIZE, '\0'));
        }
        const quint16 count = static_cast<quint16>(this->contents.size());
        NByteBuilder summary;
        summary.AddBe(quint16{ 0 }); // the first record
        summary.AddBe(count);
        summary.AddBytes(QCryptographicHash::hash(ToBytes(records), QCryptographicHash::Sha256));
        const QByteArray summaryBytes = NPackField::Pad(ToBytes(summary), SUMMARY_SIZE);

        const QByteArray& extendedHeader = this->contents.front().content.extendedHeader;
        NByteBuilder out;
        AddSignature(out, SIGNATURE_RSA_2048);
        AddIssuer(out, LIST_SIGNER);
        out.AddU8(1); // version
        AddZeros(out, 3);
        out.AddBe(quint64{ 0 }); // version of the system, which is not needed
        out.AddBe(this->contents.front().content.programId);
        out.AddBe(KIND);
        out.AddBe(quint16{ 0 }); // maker
        out.AddLe(extendedHeader.isEmpty() ? 0 : qFromLittleEndian<quint32>(extendedHeader.constData() + SAVE_FIELD));
        AddZeros(out, 0x9C - 0x5E);
        out.AddBe(quint16{ 0 }); // version of the title
        out.AddBe(count);
        out.AddBe(quint32{ 0 }); // the content that is started
        out.AddBytes(QCryptographicHash::hash(summaryBytes, QCryptographicHash::Sha256));
        out.AddBytes(summaryBytes);
        out.AddBytes(records.GetBytes());
        const QByteArray bytes = ToBytes(out);
        return bytes;
    }

    // What the installer shows
    [[nodiscard]] QByteArray MakeInfo() const
    {
        constexpr qsizetype DEPENDENCIES_FIELD = 0x40; // of the extended header
        constexpr qsizetype DEPENDENCIES_SIZE = 0x180;
        constexpr qsizetype PADDING_SIZE = 0xFC;
        constexpr quint32 CORE_VERSION = 2;
        const N3dsProgram::NContent& program = this->contents.front().content;
        NByteBuilder out;
        if(!program.extendedHeader.isEmpty() && !program.icon.isEmpty())
        {
            out.AddBytes(program.extendedHeader.sliced(DEPENDENCIES_FIELD, DEPENDENCIES_SIZE));
            AddZeros(out, DEPENDENCIES_SIZE);
            out.AddLe(CORE_VERSION);
            AddZeros(out, PADDING_SIZE);
            out.AddBytes(program.icon);
        }
        const QByteArray bytes = ToBytes(out);
        return bytes;
    }

    const std::vector<NNumbered>& contents;
};

// The header of our reader says how large the parts of the code are.
void WriteHomebrew(const NPackJob& job, const NPackInput& input, NFileWriter& out)
{
    constexpr qsizetype SHORT_SIZE = 0x20;
    constexpr quint16 HEADER_SIZE = 0x2C; // with an icon and files
    constexpr qsizetype SIZE_FIELD = 4;
    const NPackItem& headerItem = job.GetFile(HEADER);
    const QByteArray oldHeader = input.Read(headerItem, std::numeric_limits<quint16>::max());
    if(!oldHeader.startsWith("3DSX") || oldHeader.size() < SHORT_SIZE)
    {
        ThrowUnsupported(headerItem.path);
    }
    const NPackItem& program = job.GetFile(PROGRAM);
    const NPackItem* const icon = job.FindFile(ICON);
    N3dsProgram::NParts parts = N3dsProgram::GetParts(job, {}, {});

    const quint64 iconStart = (HEADER_SIZE + program.size + 3) / 4 * 4;
    const quint64 iconSize = icon ? icon->size : 0;
    const quint64 filesStart = (iconStart + iconSize + 3) / 4 * 4;
    NByteBuilder header;
    header.AddBytes(oldHeader.first(SHORT_SIZE).replace(SIZE_FIELD, 2, QByteArray("\x2C\0", 2)));
    header.AddLe(icon ? NPackField::Fit<quint32>(iconStart) : 0);
    header.AddLe(NPackField::Fit<quint32>(iconSize));
    header.AddLe(parts.files.isEmpty() ? 0 : NPackField::Fit<quint32>(filesStart));
    NPackLayout layout;
    layout.AddData(header.GetBytes());
    layout.AddFile(program);
    layout.Align(4);
    if(icon)
    {
        layout.AddFile(*icon);
        layout.Align(4);
    }
    if(!parts.files.isEmpty())
    {
        layout.AddLayout(NRomFsBuilder::MakeTree(parts.files));
    }
    layout.Write(input, out);
}

}

QStringList N3dsWriter::GetSuffixes() const
{
    return { CARTRIDGE, DOWNLOAD, PROGRAM_ONLY, QStringLiteral("cfa"), HOMEBREW };
}

QList<NPackSlot> N3dsWriter::GetSlots(const QString& suffix) const
{
    QList<NPackSlot> places;
    if(suffix == HOMEBREW)
    {
        places = {
            { HEADER, NSlotKind::ONE_FILE, { QStringLiteral("/header.bin") }, true, {}, {} },
            { PROGRAM, NSlotKind::ONE_FILE, { QStringLiteral("/code.bin") }, true, {}, {} },
            { ICON, NSlotKind::ONE_FILE, { QStringLiteral("/icon.bin"), QStringLiteral("/*.smdh") }, false, {}, {} },
            { NPackSlot::MAIN, NSlotKind::FILES, {}, false, {}, {} },
        };
    }
    else
    {
        places = N3dsProgram::GetSlots(GetMainFolder(suffix), suffix == PROGRAM_ONLY || suffix == CARTRIDGE);
    }
    return places;
}

bool N3dsWriter::IsFolderRoot([[maybe_unused]] const QString& suffix) const
{
    return true;
}

void N3dsWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    if(job.suffix == HOMEBREW)
    {
        WriteHomebrew(job, input, out);
        return;
    }
    const std::vector<NNumbered> contents = MakeContents(job, input);
    if(job.suffix == CARTRIDGE)
    {
        WriteCartridge(contents, input, out);
    }
    else if(job.suffix == DOWNLOAD)
    {
        NDownloadWriter(contents).Write(input, out);
    }
    else
    {
        contents.front().content.layout.Write(input, out);
    }
}

}
