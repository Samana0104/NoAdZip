#include "NVrmWriter.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>

#include "NArchiveError.h"
#include "NByteParser.h"
#include "NGltfNode.h"
#include "NGltfWriter.h"
#include "NHumanBones.h"
#include "NModelInput.h"

namespace NoAdZip
{

namespace
{

constexpr QLatin1StringView SLOT_CHARACTER{ "character" };
constexpr QLatin1StringView SLOT_TITLE{ "title" };
constexpr QLatin1StringView SLOT_AUTHOR{ "author" };

struct NScene
{
    QJsonObject root;
    QByteArray data;
};

[[nodiscard]] NScene ReadScene(const QByteArray& file)
{
    constexpr quint64 HEADER_SIZE = 12;
    NScene scene;
    NByteParser parser(file);
    if(!file.startsWith("glTF"))
    {
        ThrowUnsupported(QStringLiteral("glb"));
    }
    parser.Skip(HEADER_SIZE);
    while(parser.GetLeft() >= 2 * sizeof(quint32))
    {
        const quint32 size = parser.ReadLe32();
        const QByteArray kind = parser.ReadBytes(sizeof(quint32));
        const QByteArray part = parser.ReadBytes(size);
        if(kind == "JSON")
        {
            scene.root = QJsonDocument::fromJson(part).object();
        }
        else if(kind == "BIN" + QByteArray(1, '\0'))
        {
            scene.data = part;
        }
    }
    if(scene.root.isEmpty())
    {
        ThrowDamaged();
    }
    return scene;
}

// The corners of the box around all shapes
struct NBox
{
    std::array<double, 3> least{ std::numeric_limits<double>::max(), std::numeric_limits<double>::max(), std::numeric_limits<double>::max() };
    std::array<double, 3> most{ std::numeric_limits<double>::lowest(), std::numeric_limits<double>::lowest(), std::numeric_limits<double>::lowest() };
};

class NBoxFinder final
{
public:
    explicit NBoxFinder(const QJsonObject& root)
        : nodes(root.value(QStringLiteral("nodes")).toArray())
        , meshes(root.value(QStringLiteral("meshes")).toArray())
        , accessors(root.value(QStringLiteral("accessors")).toArray())
    {
        const QJsonObject scene = root.value(QStringLiteral("scenes")).toArray().at(root.value(QStringLiteral("scene")).toInt()).toObject();
        Visit(scene.value(QStringLiteral("nodes")).toArray(), {});
    }

    [[nodiscard]] const NBox& GetBox() const
    {
        return this->box;
    }

private:
    void Visit(const QJsonArray& list, const NModelPlace& place)
    {
        for(const QJsonValue& value : list)
        {
            const qsizetype index = value.toInt(-1);
            const qsizetype oldCount = this->visited.size();
            this->visited.insert(index);
            if(this->visited.size() == oldCount)
            {
                ThrowDamaged();
            }
            const QJsonObject node = this->nodes.at(index).toObject();
            const NModelPlace nodePlace = place * NGltfNode::GetPlace(node);
            const QJsonObject mesh = this->meshes.at(node.value(QStringLiteral("mesh")).toInt(-1)).toObject();
            for(const QJsonValue& part : mesh.value(QStringLiteral("primitives")).toArray())
            {
                const int points = part.toObject().value(QStringLiteral("attributes")).toObject().value(QStringLiteral("POSITION")).toInt(-1);
                AddPoints(this->accessors.at(points).toObject(), nodePlace);
            }
            Visit(node.value(QStringLiteral("children")).toArray(), nodePlace);
        }
    }

    void AddPoints(const QJsonObject& accessor, const NModelPlace& place)
    {
        constexpr int CORNER_COUNT = 8;
        const QJsonArray least = accessor.value(QStringLiteral("min")).toArray();
        const QJsonArray most = accessor.value(QStringLiteral("max")).toArray();
        for(int corner = 0; corner < CORNER_COUNT; corner++)
        {
            const auto get = [&](int axis)
            {
                const double number = NGltfNode::GetCell((corner >> axis & 1) != 0 ? most : least, axis, 0);
                return number;
            };
            const std::array<double, 3> point = place.MapPoint(get(0), get(1), get(2));
            for(size_t axis = 0; axis < point.size(); axis++)
            {
                this->box.least[axis] = std::min(this->box.least[axis], point[axis]);
                this->box.most[axis] = std::max(this->box.most[axis], point[axis]);
            }
        }
    }

    QJsonArray nodes;
    QJsonArray meshes;
    QJsonArray accessors;
    QSet<qsizetype> visited;
    NBox box;
};

[[nodiscard]] QJsonObject MakeExtension(const QString& title, const QString& author, const QJsonObject& bones)
{
    const QJsonObject about{ { QStringLiteral("name"), title }, { QStringLiteral("version"), QStringLiteral("1.0") }, { QStringLiteral("authors"), QJsonArray{ author } }, { QStringLiteral("licenseUrl"), QStringLiteral("https://vrm.dev/licenses/1.0/") }, { QStringLiteral("avatarPermission"), QStringLiteral("onlyAuthor") } };
    return { { QStringLiteral("specVersion"), QStringLiteral("1.0") }, { QStringLiteral("meta"), about }, { QStringLiteral("humanoid"), QJsonObject{ { QStringLiteral("humanBones"), bones } } } };
}

}

QStringList NVrmWriter::GetSuffixes() const
{
    return { QStringLiteral("vrm") };
}

QList<NPackSlot> NVrmWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    QList<NPackSlot> places{ { .key = SLOT_CHARACTER, .kind = NSlotKind::ONE_FILE, .patterns = { QStringLiteral("*.glb") }, .choices = {}, .value = {} } };
    for(NPackSlot place : NModelInput::GetSlots())
    {
        place.isRequired = false; // One of both is enough.
        places.push_back(place);
    }
    places.push_back({ .key = SLOT_TITLE, .kind = NSlotKind::ONE_TEXT, .patterns = {}, .isRequired = true, .choices = {}, .value = {} });
    places.push_back({ .key = SLOT_AUTHOR, .kind = NSlotKind::ONE_TEXT, .patterns = {}, .isRequired = true, .choices = {}, .value = {} });
    return places;
}

void NVrmWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    const NPackItem* const character = job.FindFile(SLOT_CHARACTER);
    QByteArray file;
    if(character)
    {
        file = input.Read(*character);
    }
    else
    {
        file = QByteArray(NGltfWriter::MakeBinary(NModelInput(job, input)));
    }
    NScene scene = ReadScene(file);
    QJsonObject bones;
    if(scene.root.contains(QStringLiteral("skins")))
    {
        bones = NHumanBones::Find(scene.root.value(QStringLiteral("nodes")).toArray());
    }
    else
    {
        const NBox box = NBoxFinder(scene.root).GetBox();
        if(box.least[0] > box.most[0])
        {
            ThrowUnsupported(QStringLiteral("glb"));
        }
        bones = NHumanBones::Make(scene.root, box.least, box.most);
    }

    const QString name = QStringLiteral("VRMC_vrm");
    QJsonArray used = scene.root.value(QStringLiteral("extensionsUsed")).toArray();
    if(!used.contains(name))
    {
        used.append(name);
    }
    QJsonObject extensions = scene.root.value(QStringLiteral("extensions")).toObject();
    extensions.insert(name, MakeExtension(job.values.value(SLOT_TITLE), job.values.value(SLOT_AUTHOR), bones));
    scene.root.insert(QStringLiteral("extensionsUsed"), used);
    scene.root.insert(QStringLiteral("extensions"), extensions);
    out.Write(NGltfWriter::MakeBinary(QJsonDocument(scene.root).toJson(QJsonDocument::Compact), std::span(reinterpret_cast<const quint8*>(scene.data.constData()), static_cast<size_t>(scene.data.size()))));
}

}
