#pragma once

#include <QSet>

#include "NFileReader.h"
#include "NPackedReader.h"

namespace NoAdZip
{

// A file with the assets of a game made with Unity. Assets with a name become files.
class NUnityAssets final
{
public:
    // Opens another file that has the data of large assets. Returns nullptr if it is not there.
    using NFindFile = std::function<NFileReaderPtr(const QString& name)>;

    NUnityAssets(NPackedReader& reader, NFileReaderPtr file, NFindFile findFile);

    [[nodiscard]] static bool IsMatch(const NFileReader& file);
    // Returns the number of files that were added.
    size_t AddFiles();

private:
    // One field in the description of a kind of asset
    struct NNode
    {
        int level = 0;
        bool isArray = false;
        QByteArray type;
        QByteArray name;
        qint32 size = 0; // -1 if it can change
        quint32 flags = 0;
    };
    struct NKind
    {
        qint32 number = 0;
        std::vector<NNode> nodes; // empty in most finished games
    };
    struct NAsset
    {
        qint64 id = 0;
        NExtent data;
        qint32 kind = 0;
        size_t kindIndex = SIZE_MAX;
    };
    using NFields = std::map<QByteArray, NExtent>;

    class NCursor;

    void ReadHeader();
    void ReadKinds(NCursor& cursor);
    [[nodiscard]] NKind ReadKind(NCursor& cursor, bool isReference) const;
    [[nodiscard]] static std::vector<NNode> ReadNodes(NCursor& cursor, quint32 version);
    static void ReadOldNode(NCursor& cursor, std::vector<NNode>& nodes, int level);
    void ReadAssets(NCursor& cursor);
    // Finds the fields of an asset by the description of its kind.
    [[nodiscard]] NFields FindFields(const NAsset& asset, bool isNameEnough) const;
    [[nodiscard]] NFields FindKnownFields(const NAsset& asset) const;
    [[nodiscard]] bool IsAtLeast(int major, int minor) const;

    bool AddAsset(const NAsset& asset);
    void AddPicture(const NFields& fields, const NAsset& asset, const QString& name);
    [[nodiscard]] bool AddSound(const NFileReaderPtr& source, const NExtent& data, const NAsset& asset, const QString& name);
    // The data of a field, or the place in another file that it names
    [[nodiscard]] std::pair<NFileReaderPtr, NExtent> FindStream(const NFields& fields, const QByteArray& prefix) const;
    [[nodiscard]] qint64 ReadNumber(const NFields& fields, const QByteArray& name) const;
    [[nodiscard]] QByteArray ReadString(const NFields& fields, const QByteArray& name) const;
    // Two assets can have the same name.
    [[nodiscard]] QString MakePath(const NAsset& asset, const QString& name, const QString& suffix);

    NPackedReader* reader;
    NFileReaderPtr file;
    NFindFile findFile;
    quint32 version = 0;
    quint64 listStart = 0;
    quint64 dataStart = 0;
    bool isBigEndian = false;
    bool hasNodes = false;
    int majorVersion = 0; // of Unity
    int minorVersion = 0;
    std::vector<NKind> kinds;
    std::vector<NAsset> assets;
    QSet<QString> usedPaths;
};

}
