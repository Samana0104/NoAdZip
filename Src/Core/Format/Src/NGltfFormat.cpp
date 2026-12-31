#include "NGltfFormat.h"

#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QUrl>

#include "NByteParser.h"
#include "NDocumentFiles.h"
#include "NDracoFormat.h"
#include "NMeshoptBlock.h"
#include "NModelFiles.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 HEADER_SIZE = 12;

[[nodiscard]] std::span<const quint8> GetSpan(const QByteArray& data)
{
    return { reinterpret_cast<const quint8*>(data.constData()), static_cast<size_t>(data.size()) };
}

// An offset or a count. Negative numbers and other types count as damaged.
[[nodiscard]] quint64 GetNumber(const QJsonObject& object, const QString& name, quint64 missing = 0)
{
    constexpr double MAX_NUMBER = 9e15;
    const QJsonValue value = object.value(name);
    const double number = value.toDouble(-1);
    if(!value.isUndefined() && !(number >= 0 && number <= MAX_NUMBER))
    {
        ThrowDamaged();
    }
    return value.isUndefined() ? missing : static_cast<quint64>(number);
}

[[nodiscard]] double GetCell(const QJsonArray& numbers, qsizetype index, double missing)
{
    const double number = numbers.at(index).toDouble(missing);
    return number;
}

// The numbers of an accessor, which is a list of points, normals, or indices
struct NNumbers
{
    size_t width = 1;
    size_t count = 0;
    std::vector<float> values;
};

[[nodiscard]] size_t GetTypeWidth(const QString& type)
{
    struct NWidth
    {
        QLatin1StringView type;
        size_t width;
    };
    static constexpr std::array WIDTHS{ NWidth{ QLatin1StringView("SCALAR"), 1 }, NWidth{ QLatin1StringView("VEC2"), 2 }, NWidth{ QLatin1StringView("VEC3"), 3 }, NWidth{ QLatin1StringView("VEC4"), 4 } };
    const auto found = std::ranges::find(WIDTHS, type, &NWidth::type);
    if(found == WIDTHS.end())
    {
        ThrowDamaged();
    }
    return found->width;
}

enum class NComponent
{
    INT8 = 5120,
    UINT8 = 5121,
    INT16 = 5122,
    UINT16 = 5123,
    UINT32 = 5125,
    FLOAT32 = 5126
};

[[nodiscard]] size_t GetComponentSize(NComponent type)
{
    size_t size = 0;
    switch(type)
    {
    case NComponent::INT8:
    case NComponent::UINT8:
        size = sizeof(quint8);
        break;
    case NComponent::INT16:
    case NComponent::UINT16:
        size = sizeof(quint16);
        break;
    case NComponent::UINT32:
    case NComponent::FLOAT32:
        size = sizeof(quint32);
        break;
    default:
        ThrowDamaged();
    }
    return size;
}

template <typename TNumber>
[[nodiscard]] float ReadScaled(const char* data, bool isNormalized)
{
    const float value = static_cast<float>(qFromLittleEndian<TNumber>(data));
    return isNormalized ? value / static_cast<float>(std::numeric_limits<TNumber>::max()) : value;
}

[[nodiscard]] float ReadFloat(const char* data, NComponent type, bool isNormalized)
{
    float value = 0;
    switch(type)
    {
    case NComponent::INT8:
        value = std::max(ReadScaled<qint8>(data, isNormalized), isNormalized ? -1.0F : std::numeric_limits<float>::lowest());
        break;
    case NComponent::UINT8:
        value = ReadScaled<quint8>(data, isNormalized);
        break;
    case NComponent::INT16:
        value = std::max(ReadScaled<qint16>(data, isNormalized), isNormalized ? -1.0F : std::numeric_limits<float>::lowest());
        break;
    case NComponent::UINT16:
        value = ReadScaled<quint16>(data, isNormalized);
        break;
    case NComponent::UINT32:
        value = ReadScaled<quint32>(data, isNormalized);
        break;
    case NComponent::FLOAT32:
        value = qFromLittleEndian<float>(data);
        break;
    }
    return value;
}

[[nodiscard]] quint32 ReadIndex(const char* data, NComponent type)
{
    quint32 index = 0;
    switch(type)
    {
    case NComponent::UINT8:
        index = static_cast<quint8>(*data);
        break;
    case NComponent::UINT16:
        index = qFromLittleEndian<quint16>(data);
        break;
    case NComponent::UINT32:
        index = qFromLittleEndian<quint32>(data);
        break;
    default:
        ThrowDamaged();
    }
    return index;
}

// The scene. Version 1 of the format has names where version 2 has numbers, so every reference is a JSON value here.
class NGltfScene final
{
public:
    NGltfScene(NFileReaderPtr file, QJsonObject root, std::optional<NExtent> chunk)
        : file(std::move(file))
        , root(std::move(root))
        , chunk(chunk)
    {
    }

    [[nodiscard]] QJsonObject Find(const QString& list, const QJsonValue& reference) const
    {
        const QJsonValue items = this->root.value(list);
        QJsonValue item;
        if(reference.isString())
        {
            item = items.toObject().value(reference.toString());
        }
        else if(reference.isDouble() && reference.toDouble() >= 0)
        {
            item = items.toArray().at(reference.toInt());
        }
        return item.toObject();
    }

    // All references of a list
    [[nodiscard]] std::vector<QJsonValue> List(const QString& list) const
    {
        const QJsonValue items = this->root.value(list);
        std::vector<QJsonValue> references;
        for(const QString& name : items.toObject().keys())
        {
            references.emplace_back(name);
        }
        for(qsizetype index = 0; index < items.toArray().size(); index++)
        {
            references.emplace_back(index);
        }
        return references;
    }

    [[nodiscard]] const QJsonObject& GetRoot() const
    {
        return this->root;
    }

    // Opens a buffer or an image that has an address. Returns nullptr for a file that is not there.
    [[nodiscard]] NFileReaderPtr OpenAddress(const QString& address) const
    {
        const QString data = QStringLiteral("data:");
        const QString encoded = QStringLiteral(";base64,");
        NFileReaderPtr opened;
        if(address.startsWith(data))
        {
            const qsizetype start = address.indexOf(encoded);
            if(start >= 0)
            {
                opened = NDocumentFiles::Wrap(this->file, QByteArray::fromBase64(QStringView(address).sliced(start + encoded.size()).toLatin1()));
            }
        }
        else
        {
            // Only files below the folder of the model
            const QString path = QUrl::fromPercentEncoding(address.toUtf8());
            const bool isInside = !path.isEmpty() && !path.contains(QLatin1Char(':')) && !path.contains(QStringLiteral("..")) && !path.startsWith(QLatin1Char('/')) && !path.startsWith(QLatin1Char('\\'));
            const QString full = QFileInfo(this->file->GetPath()).path() + QLatin1Char('/') + path;
            if(isInside && QFileInfo(full).isFile())
            {
                opened = std::make_shared<NFileReader>(full);
            }
        }
        return opened;
    }

    [[nodiscard]] QByteArray ReadBuffer(const QJsonValue& reference, quint64 offset, quint64 size)
    {
        const NFileReaderPtr buffer = GetBuffer(reference);
        if(size > NDocumentFiles::MAX_SIZE)
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
        const QByteArray data = buffer->ReadBlock(offset, size);
        return data;
    }

    // Where the data of a view is, if it is not packed
    [[nodiscard]] std::pair<NFileReaderPtr, NExtent> GetView(const QJsonValue& reference)
    {
        const QJsonObject view = Find(QStringLiteral("bufferViews"), reference);
        const NExtent extent{ GetNumber(view, QStringLiteral("byteOffset")), GetNumber(view, QStringLiteral("byteLength")) };
        std::pair<NFileReaderPtr, NExtent> found{ GetBuffer(view.value(QStringLiteral("buffer"))), extent };
        return found;
    }

    [[nodiscard]] NNumbers ReadNumbers(const QJsonValue& reference)
    {
        const QJsonObject accessor = Find(QStringLiteral("accessors"), reference);
        const NComponent type = static_cast<NComponent>(accessor.value(QStringLiteral("componentType")).toInt());
        const bool isNormalized = accessor.value(QStringLiteral("normalized")).toBool();
        const size_t size = GetComponentSize(type);
        NNumbers numbers;
        numbers.width = GetTypeWidth(accessor.value(QStringLiteral("type")).toString());
        numbers.count = GetCount(accessor);
        numbers.values.assign(numbers.count * numbers.width, 0);
        const size_t itemSize = numbers.width * size;
        const auto store = [&numbers, type, size, isNormalized](size_t item, const char* data)
        {
            for(size_t index = 0; index < numbers.width; index++)
            {
                numbers.values[item * numbers.width + index] = ReadFloat(data + index * size, type, isNormalized);
            }
        };
        if(accessor.contains(QStringLiteral("bufferView")))
        {
            const auto [data, stride] = ReadItems(accessor, accessor, numbers.count, itemSize);
            for(size_t item = 0; item < numbers.count; item++)
            {
                store(item, data.constData() + item * stride);
            }
        }
        const QJsonObject sparse = accessor.value(QStringLiteral("sparse")).toObject();
        if(!sparse.isEmpty())
        {
            const size_t count = GetCount(sparse);
            const QJsonObject places = sparse.value(QStringLiteral("indices")).toObject();
            const NComponent placeType = static_cast<NComponent>(places.value(QStringLiteral("componentType")).toInt());
            const auto [indices, indexStride] = ReadItems(places, {}, count, GetComponentSize(placeType));
            const auto [values, valueStride] = ReadItems(sparse.value(QStringLiteral("values")).toObject(), {}, count, itemSize);
            for(size_t item = 0; item < count; item++)
            {
                const quint32 place = ReadIndex(indices.constData() + item * indexStride, placeType);
                if(place >= numbers.count)
                {
                    ThrowDamaged();
                }
                store(place, values.constData() + item * valueStride);
            }
        }
        return numbers;
    }

    [[nodiscard]] std::vector<quint32> ReadIndices(const QJsonValue& reference)
    {
        const QJsonObject accessor = Find(QStringLiteral("accessors"), reference);
        const NComponent type = static_cast<NComponent>(accessor.value(QStringLiteral("componentType")).toInt());
        std::vector<quint32> indices(GetCount(accessor));
        const auto [data, stride] = ReadItems(accessor, accessor, indices.size(), GetComponentSize(type));
        for(size_t item = 0; item < indices.size(); item++)
        {
            indices[item] = ReadIndex(data.constData() + item * stride, type);
        }
        return indices;
    }

    [[nodiscard]] static size_t GetCount(const QJsonObject& object)
    {
        const quint64 count = GetNumber(object, QStringLiteral("count"));
        if(count > NModelFiles::MAX_POINTS)
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
        return static_cast<size_t>(count);
    }

private:
    [[nodiscard]] NFileReaderPtr GetBuffer(const QJsonValue& reference)
    {
        const std::scoped_lock lock(this->mutex);
        const QString key = reference.toVariant().toString();
        const auto known = this->buffers.constFind(key);
        if(known != this->buffers.cend())
        {
            return *known;
        }
        const QJsonObject buffer = Find(QStringLiteral("buffers"), reference);
        const QString address = buffer.value(QStringLiteral("uri")).toString();
        NFileReaderPtr opened;
        if(this->chunk && (key == QLatin1StringView("0") || key == QLatin1StringView("binary_glTF")) && (address.isEmpty() || reference.isString()))
        {
            opened = std::make_shared<NFileReader>(this->file, std::vector<NExtent>{ *this->chunk });
        }
        else if(!address.isEmpty())
        {
            opened = OpenAddress(address);
        }
        if(!opened)
        {
            throw NArchiveError(NArchiveErrorKind::MISSING_VOLUME, address.left(200));
        }
        this->buffers.insert(key, opened);
        return opened;
    }

    // The bytes of count items that a view holds, and the distance between them
    [[nodiscard]] std::pair<QByteArray, size_t> ReadItems(const QJsonObject& place, const QJsonObject& accessor, size_t count, size_t itemSize)
    {
        const QJsonValue reference = place.value(QStringLiteral("bufferView"));
        const QJsonObject view = Find(QStringLiteral("bufferViews"), reference);
        const quint64 offset = GetNumber(place, QStringLiteral("byteOffset"));
        const quint64 stored = GetNumber(view, QStringLiteral("byteStride"), GetNumber(accessor, QStringLiteral("byteStride")));
        const size_t stride = stored == 0 ? itemSize : static_cast<size_t>(stored);
        const quint64 size = count == 0 ? 0 : quint64{ stride } * (count - 1) + itemSize;
        if(count == 0)
        {
            return { QByteArray(), stride };
        }
        const QJsonObject extensions = view.value(QStringLiteral("extensions")).toObject();
        const QJsonObject packed = extensions.value(extensions.contains(QStringLiteral("KHR_meshopt_compression")) ? QStringLiteral("KHR_meshopt_compression") : QStringLiteral("EXT_meshopt_compression")).toObject();
        QByteArray data;
        if(!packed.isEmpty())
        {
            const std::shared_ptr<const QByteArray> unpacked = Unpack(reference, packed);
            const quint64 total = static_cast<quint64>(unpacked->size());
            if(offset > total || size > total - offset)
            {
                ThrowDamaged();
            }
            data = unpacked->mid(static_cast<qsizetype>(offset), static_cast<qsizetype>(size));
        }
        else
        {
            const quint64 length = GetNumber(view, QStringLiteral("byteLength"), std::numeric_limits<quint32>::max());
            if(offset > length || size > length - offset)
            {
                ThrowDamaged();
            }
            data = ReadBuffer(view.value(QStringLiteral("buffer")), GetNumber(view, QStringLiteral("byteOffset")) + offset, size);
        }
        return { data, stride };
    }

    // Many meshes can be in one packed view, so it is unpacked once.
    [[nodiscard]] std::shared_ptr<const QByteArray> Unpack(const QJsonValue& reference, const QJsonObject& packed)
    {
        const size_t count = GetCount(packed);
        const size_t stride = static_cast<size_t>(GetNumber(packed, QStringLiteral("byteStride")));
        constexpr size_t MAX_STRIDE = 256;
        if(stride == 0 || stride > MAX_STRIDE)
        {
            ThrowDamaged();
        }
        const std::scoped_lock lock(this->unpackMutex);
        std::shared_ptr<const QByteArray>& kept = this->unpacked[reference.toInt()];
        if(kept)
        {
            return kept;
        }
        this->unpackedSize += count * stride;
        if(this->unpackedSize > NDocumentFiles::MAX_SIZE)
        {
            this->unpackedSize -= count * stride;
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
        const QByteArray source = ReadBuffer(packed.value(QStringLiteral("buffer")), GetNumber(packed, QStringLiteral("byteOffset")), GetNumber(packed, QStringLiteral("byteLength")));
        const QString mode = packed.value(QStringLiteral("mode")).toString();
        const QString filter = packed.value(QStringLiteral("filter")).toString();
        std::vector<quint8> data;
        if(mode == QLatin1StringView("ATTRIBUTES"))
        {
            data = NMeshoptBlock::DecodeVertices(GetSpan(source), count, stride);
        }
        else
        {
            const std::vector<quint32> indices = mode == QLatin1StringView("TRIANGLES") ? NMeshoptBlock::DecodeTriangles(GetSpan(source), count) : NMeshoptBlock::DecodeIndices(GetSpan(source), count);
            if(stride != sizeof(quint16) && stride != sizeof(quint32))
            {
                ThrowDamaged();
            }
            data.resize(count * stride);
            for(size_t index = 0; index < indices.size(); index++)
            {
                const quint32 stored = qToLittleEndian(indices[index]);
                std::memcpy(data.data() + index * stride, &stored, stride);
            }
        }
        if(filter == QLatin1StringView("OCTAHEDRAL"))
        {
            NMeshoptBlock::ApplyOctahedron(data, stride);
        }
        else if(filter == QLatin1StringView("EXPONENTIAL"))
        {
            NMeshoptBlock::ApplyExponent(data);
        }
        else if(filter == QLatin1StringView("COLOR"))
        {
            NMeshoptBlock::ApplyColor(data, stride);
        }
        else if(filter == QLatin1StringView("QUATERNION"))
        {
            ThrowUnsupported(filter); // only for animations
        }
        kept = std::make_shared<const QByteArray>(reinterpret_cast<const char*>(data.data()), static_cast<qsizetype>(data.size()));
        return kept;
    }

    NFileReaderPtr file;
    QJsonObject root;
    std::optional<NExtent> chunk; // the data behind the JSON text
    std::mutex mutex;
    QHash<QString, NFileReaderPtr> buffers;
    std::mutex unpackMutex;
    std::map<int, std::shared_ptr<const QByteArray>> unpacked;
    quint64 unpackedSize = 0;
};

// What a part of a mesh needs to know about its material
struct NSurface
{
    int number = -1;
    // Where the texture is moved to: u' = u * m[0] + v * m[2] + m[4], and so on. Packed coordinates need this.
    std::array<double, 6> move{ 1, 0, 0, 1, 0, 0 };
};

// Builds one mesh out of its parts. Parts can share their points.
class NGltfMesh final
{
public:
    NGltfMesh(NGltfScene& scene, const QHash<QString, NSurface>& materials)
        : scene(scene)
        , materials(materials)
    {
    }

    [[nodiscard]] NModelMeshPtr Load(const QJsonObject& source)
    {
        for(const QJsonValue& part : source.value(QStringLiteral("primitives")).toArray())
        {
            AddPart(part.toObject());
        }
        NModelMeshPtr result = std::make_shared<const NModelMesh>(std::move(this->mesh));
        return result;
    }

private:
    // How the corners of a part are connected
    enum class NMode
    {
        POINTS,
        LINES,
        LINE_LOOP,
        LINE_STRIP,
        TRIANGLES,
        TRIANGLE_STRIP,
        TRIANGLE_FAN
    };

    struct NRange
    {
        quint32 start = 0;
        quint32 count = 0;
    };

    void AddPart(const QJsonObject& part)
    {
        const QJsonObject attributes = part.value(QStringLiteral("attributes")).toObject();
        const NSurface surface = this->materials.value(part.value(QStringLiteral("material")).toVariant().toString());
        const int material = surface.number;
        const size_t oldCoords = this->mesh.coords.size();
        const QJsonObject draco = part.value(QStringLiteral("extensions")).toObject().value(QStringLiteral("KHR_draco_mesh_compression")).toObject();
        if(!draco.isEmpty())
        {
            AddDraco(draco, material);
            MoveCoords(oldCoords, surface);
            return;
        }
        const QString position = QStringLiteral("POSITION");
        if(!attributes.contains(position))
        {
            return;
        }
        const NRange points = AddValues(attributes.value(position), this->mesh.points);
        const NRange normals = AddValues(attributes.value(QStringLiteral("NORMAL")), this->mesh.normals);
        const QJsonValue coordReference = attributes.value(QStringLiteral("TEXCOORD_0"));
        const NRange coords = AddValues(coordReference, this->mesh.coords);
        MoveCoords(oldCoords, surface);
        AddColors(attributes.value(QStringLiteral("COLOR_0")), points);

        std::vector<quint32> indices;
        const QJsonValue indexReference = part.value(QStringLiteral("indices"));
        if(indexReference.isUndefined())
        {
            indices.resize(points.count);
            std::iota(indices.begin(), indices.end(), 0U);
        }
        else
        {
            indices = this->scene.ReadIndices(indexReference);
        }
        if(!indices.empty() && std::ranges::max(indices) >= points.count)
        {
            ThrowDamaged();
        }
        const auto add = [&](size_t place)
        {
            const quint32 index = indices[place];
            this->mesh.corners.push_back({ points.start + index, index < coords.count ? coords.start + index : NModelMesh::NONE, index < normals.count ? normals.start + index : NModelMesh::NONE });
        };
        Connect(static_cast<NMode>(part.value(QStringLiteral("mode")).toInt(static_cast<int>(NMode::TRIANGLES))), indices.size(), material, add);
    }

    void Connect(NMode mode, size_t count, int material, const std::function<void(size_t)>& add)
    {
        const auto addFace = [this, material, &add](std::initializer_list<size_t> places)
        {
            for(const size_t place : places)
            {
                add(place);
            }
            this->mesh.EndFace(material);
        };
        switch(mode)
        {
        case NMode::POINTS:
            for(size_t index = 0; index < count; index++)
            {
                addFace({ index });
            }
            break;
        case NMode::LINES:
            for(size_t index = 0; index + 1 < count; index += 2)
            {
                addFace({ index, index + 1 });
            }
            break;
        case NMode::LINE_LOOP:
        case NMode::LINE_STRIP:
            for(size_t index = 0; index + 1 < count; index++)
            {
                addFace({ index, index + 1 });
            }
            if(mode == NMode::LINE_LOOP && count > 2)
            {
                addFace({ count - 1, 0 });
            }
            break;
        case NMode::TRIANGLES:
            for(size_t index = 0; index + 2 < count; index += 3)
            {
                addFace({ index, index + 1, index + 2 });
            }
            break;
        case NMode::TRIANGLE_STRIP:
            for(size_t index = 0; index + 2 < count; index++)
            {
                const size_t odd = index % 2;
                addFace({ index, index + 1 + odd, index + 2 - odd });
            }
            break;
        case NMode::TRIANGLE_FAN:
            for(size_t index = 1; index + 1 < count; index++)
            {
                addFace({ 0, index, index + 1 });
            }
            break;
        default:
            ThrowDamaged();
        }
    }

    void AddDraco(const QJsonObject& draco, int material)
    {
        const auto [buffer, extent] = this->scene.GetView(draco.value(QStringLiteral("bufferView")));
        if(extent.size > NDocumentFiles::MAX_SIZE)
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
        const QByteArray data = buffer->ReadBlock(extent.offset, extent.size);
        const std::vector<NDracoAttribute> stored = NDracoBlock::Decode(GetSpan(data));
        const QJsonObject numbers = draco.value(QStringLiteral("attributes")).toObject();
        const auto find = [&stored, &numbers](const QString& name)
        {
            const QJsonValue number = numbers.value(name);
            const auto found = std::ranges::find(stored, static_cast<quint32>(number.toInt(-1)), &NDracoAttribute::id);
            return number.isUndefined() || found == stored.end() ? nullptr : &*found;
        };
        NDracoFormat::Append(this->mesh, { find(QStringLiteral("POSITION")), find(QStringLiteral("NORMAL")), find(QStringLiteral("TEXCOORD_0")), find(QStringLiteral("COLOR_0")) }, material);
    }

    // In glTF the first row of a texture is at the top.
    void MoveCoords(size_t start, const NSurface& surface)
    {
        for(size_t index = start; index < this->mesh.coords.size(); index++)
        {
            std::array<float, 2>& coord = this->mesh.coords[index];
            const double u = coord[0];
            const double v = coord[1];
            coord[0] = static_cast<float>(u * surface.move[0] + v * surface.move[2] + surface.move[4]);
            coord[1] = static_cast<float>(1 - (u * surface.move[1] + v * surface.move[3] + surface.move[5]));
        }
    }

    // Returns where the values are in the list. Values that were added before are used again.
    template <size_t SIZE>
    [[nodiscard]] NRange AddValues(const QJsonValue& reference, std::vector<std::array<float, SIZE>>& out)
    {
        if(reference.isUndefined())
        {
            return {};
        }
        const QString key = QStringLiteral("%1-%2").arg(SIZE).arg(reference.toVariant().toString()) + (static_cast<void*>(&out) == &this->mesh.normals ? QStringLiteral("n") : QString());
        const auto known = this->ranges.constFind(key);
        if(known != this->ranges.cend())
        {
            return *known;
        }
        const NNumbers numbers = this->scene.ReadNumbers(reference);
        const NRange range{ static_cast<quint32>(out.size()), static_cast<quint32>(numbers.count) };
        if(numbers.width < SIZE || out.size() + numbers.count > NModelFiles::MAX_POINTS)
        {
            ThrowDamaged();
        }
        out.reserve(out.size() + numbers.count);
        for(size_t item = 0; item < numbers.count; item++)
        {
            std::array<float, SIZE> value{};
            std::copy_n(numbers.values.begin() + static_cast<std::ptrdiff_t>(item * numbers.width), SIZE, value.begin());
            out.push_back(value);
        }
        this->ranges.insert(key, range);
        return range;
    }

    void AddColors(const QJsonValue& reference, const NRange& points)
    {
        if(!reference.isUndefined())
        {
            const NNumbers numbers = this->scene.ReadNumbers(reference);
            this->mesh.colors.resize(this->mesh.points.size(), { 1, 1, 1 });
            for(size_t item = 0; item < std::min<size_t>(numbers.count, points.count) && numbers.width >= 3; item++)
            {
                std::copy_n(numbers.values.begin() + static_cast<std::ptrdiff_t>(item * numbers.width), 3, this->mesh.colors[points.start + item].begin());
            }
        }
        if(!this->mesh.colors.empty())
        {
            this->mesh.colors.resize(this->mesh.points.size(), { 1, 1, 1 });
        }
    }

    NGltfScene& scene;
    const QHash<QString, NSurface>& materials;
    NModelMesh mesh;
    QHash<QString, NRange> ranges;
};

[[nodiscard]] NModelPlace GetPlace(const QJsonObject& node)
{
    const QJsonArray matrix = node.value(QStringLiteral("matrix")).toArray();
    NModelPlace place;
    if(matrix.size() == static_cast<qsizetype>(place.cells.size()))
    {
        for(size_t cell = 0; cell < place.cells.size(); cell++)
        {
            place.cells[cell] = GetCell(matrix, static_cast<qsizetype>(cell), 0);
        }
    }
    else
    {
        const QJsonArray move = node.value(QStringLiteral("translation")).toArray();
        const QJsonArray turn = node.value(QStringLiteral("rotation")).toArray();
        const QJsonArray scale = node.value(QStringLiteral("scale")).toArray();
        place = NModelPlace::Move(GetCell(move, 0, 0), GetCell(move, 1, 0), GetCell(move, 2, 0)) * (NModelPlace::Turn(GetCell(turn, 0, 0), GetCell(turn, 1, 0), GetCell(turn, 2, 0), GetCell(turn, 3, 1)) * NModelPlace::Scale(GetCell(scale, 0, 1), GetCell(scale, 1, 1), GetCell(scale, 2, 1)));
    }
    return place;
}

class NGltfReader final
{
public:
    NGltfReader(NFileReaderPtr file, const QJsonObject& root, std::optional<NExtent> chunk)
        : file(file)
        , scene(std::make_shared<NGltfScene>(std::move(file), root, chunk))
        , chunk(chunk)
    {
    }

    [[nodiscard]] NArchiveReaderPtr Read()
    {
        AddImages();
        AddMaterials();
        AddMeshes();
        this->files.Finish();
        if(this->chunk)
        {
            AddScene();
        }
        return std::move(this->reader);
    }

private:
    void AddImages()
    {
        for(const QJsonValue& reference : this->scene->List(QStringLiteral("images")))
        {
            const QJsonObject image = this->scene->Find(QStringLiteral("images"), reference);
            const QString address = image.value(QStringLiteral("uri")).toString();
            const QJsonObject old = image.value(QStringLiteral("extensions")).toObject().value(QStringLiteral("KHR_binary_glTF")).toObject();
            const QJsonValue view = old.isEmpty() ? image.value(QStringLiteral("bufferView")) : old.value(QStringLiteral("bufferView"));
            const QString key = reference.toVariant().toString();
            const QString name = image.value(QStringLiteral("name")).toString();
            try
            {
                if(!view.isUndefined())
                {
                    const auto [buffer, extent] = this->scene->GetView(view);
                    this->textures.insert(key, this->files.AddTexture(name, buffer, extent));
                }
                else if(address.startsWith(QStringLiteral("data:")))
                {
                    const NFileReaderPtr data = this->scene->OpenAddress(address);
                    if(data)
                    {
                        this->textures.insert(key, this->files.AddTexture(name, data, NExtent{ 0, data->GetSize() }));
                    }
                }
                else
                {
                    this->textures.insert(key, address); // a file next to the model
                }
            }
            catch(const NArchiveError& error)
            {
                this->files.KeepError(error);
            }
        }
    }

    // Newer pictures have a place of their own, for programs that do not know them.
    [[nodiscard]] QString FindTexture(const QJsonValue& reference) const
    {
        const QJsonObject texture = this->scene->Find(QStringLiteral("textures"), reference);
        const QString source = QStringLiteral("source");
        QJsonValue image = texture.value(source);
        for(const QJsonValue& extension : texture.value(QStringLiteral("extensions")).toObject())
        {
            image = image.isUndefined() ? extension.toObject().value(source) : image;
        }
        const QString path = this->textures.value(image.toVariant().toString());
        return path;
    }

    void AddMaterials()
    {
        for(const QJsonValue& reference : this->scene->List(QStringLiteral("materials")))
        {
            const QJsonObject source = this->scene->Find(QStringLiteral("materials"), reference);
            const QJsonObject extensions = source.value(QStringLiteral("extensions")).toObject();
            const QJsonObject metal = source.value(QStringLiteral("pbrMetallicRoughness")).toObject();
            const QJsonObject gloss = extensions.value(QStringLiteral("KHR_materials_pbrSpecularGlossiness")).toObject();
            const QJsonObject common = extensions.value(QStringLiteral("KHR_materials_common")).toObject();
            const QJsonValue old = (common.isEmpty() ? source : common).value(QStringLiteral("values")).toObject().value(QStringLiteral("diffuse"));
            NModelMaterial material;
            material.name = source.value(QStringLiteral("name")).toString();
            material.color = { 1, 1, 1 };
            QJsonArray color = metal.value(QStringLiteral("baseColorFactor")).toArray();
            QJsonObject picture = metal.value(QStringLiteral("baseColorTexture")).toObject();
            QJsonValue texture = picture.value(QStringLiteral("index"));
            if(texture.isUndefined() && !gloss.isEmpty())
            {
                color = gloss.value(QStringLiteral("diffuseFactor")).toArray();
                picture = gloss.value(QStringLiteral("diffuseTexture")).toObject();
                texture = picture.value(QStringLiteral("index"));
            }
            if(old.isArray())
            {
                color = old.toArray();
            }
            else if(old.isString())
            {
                texture = old;
            }
            for(size_t channel = 0; channel < material.color.size(); channel++)
            {
                material.color[channel] = GetCell(color, static_cast<qsizetype>(channel), 1);
            }
            material.alpha = GetCell(color, 3, 1);
            material.texture = FindTexture(texture);
            const QJsonObject move = picture.value(QStringLiteral("extensions")).toObject().value(QStringLiteral("KHR_texture_transform")).toObject();
            const QJsonArray offset = move.value(QStringLiteral("offset")).toArray();
            const QJsonArray scale = move.value(QStringLiteral("scale")).toArray();
            const double angle = move.value(QStringLiteral("rotation")).toDouble();
            const double width = GetCell(scale, 0, 1);
            const double height = GetCell(scale, 1, 1);
            NSurface surface;
            surface.number = this->files.AddMaterial(std::move(material));
            surface.move = { std::cos(angle) * width, std::sin(angle) * width, -std::sin(angle) * height, std::cos(angle) * height, GetCell(offset, 0, 0), GetCell(offset, 1, 0) };
            this->materials->insert(reference.toVariant().toString(), surface);
        }
    }

    void AddMesh(const QJsonValue& reference, const QString& nodeName, const NModelPlace& place)
    {
        const QJsonObject mesh = this->scene->Find(QStringLiteral("meshes"), reference);
        if(mesh.isEmpty())
        {
            return;
        }
        const QString name = nodeName.isEmpty() ? mesh.value(QStringLiteral("name")).toString() : nodeName;
        this->files.AddMesh(name, [scene = this->scene, materials = this->materials, mesh]
                            {
                                NModelMeshPtr loaded = NGltfMesh(*scene, *materials).Load(mesh);
                                return loaded;
                            },
                            place);
        this->usedMeshes.insert(reference.toVariant().toString());
    }

    void AddMeshes()
    {
        const std::vector<QJsonValue> nodes = this->scene->List(QStringLiteral("nodes"));
        const QString children = QStringLiteral("children");
        QSet<QString> inner;
        for(const QJsonValue& node : nodes)
        {
            for(const QJsonValue& child : this->scene->Find(QStringLiteral("nodes"), node).value(children).toArray())
            {
                inner.insert(child.toVariant().toString());
            }
        }
        struct NStep
        {
            QJsonValue node;
            NModelPlace place;
        };
        std::vector<NStep> open;
        for(auto node = nodes.rbegin(); node != nodes.rend(); node++)
        {
            if(!inner.contains(node->toVariant().toString()))
            {
                open.push_back({ *node, {} });
            }
        }
        QSet<QString> visited;
        while(!open.empty())
        {
            const NStep step = open.back();
            open.pop_back();
            const QString key = step.node.toVariant().toString();
            if(visited.contains(key))
            {
                continue;
            }
            visited.insert(key);
            const QJsonObject node = this->scene->Find(QStringLiteral("nodes"), step.node);
            const NModelPlace place = step.place * GetPlace(node);
            // The bones place a mesh that has a skin.
            const NModelPlace meshPlace = node.contains(QStringLiteral("skin")) ? NModelPlace() : place;
            const QString name = node.value(QStringLiteral("name")).toString();
            if(node.contains(QStringLiteral("mesh")))
            {
                AddMesh(node.value(QStringLiteral("mesh")), name, meshPlace);
            }
            for(const QJsonValue& mesh : node.value(QStringLiteral("meshes")).toArray())
            {
                AddMesh(mesh, name, meshPlace);
            }
            const QJsonArray below = node.value(children).toArray();
            for(qsizetype child = below.size() - 1; child >= 0; child--)
            {
                open.push_back({ below.at(child), place });
            }
        }
        // Meshes that are not in the scene
        for(const QJsonValue& reference : this->scene->List(QStringLiteral("meshes")))
        {
            if(!this->usedMeshes.contains(reference.toVariant().toString()))
            {
                AddMesh(reference, QString(), {});
            }
        }
    }

    // The same scene as text, which other programs can open
    void AddScene()
    {
        QJsonObject root = this->scene->GetRoot();
        QJsonArray buffers = root.value(QStringLiteral("buffers")).toArray();
        QJsonObject first = buffers.at(0).toObject();
        const bool isNew = !buffers.isEmpty() && !first.contains(QStringLiteral("uri"));
        if(isNew)
        {
            first.insert(QStringLiteral("uri"), QStringLiteral("scene.bin"));
            buffers.replace(0, first);
            root.insert(QStringLiteral("buffers"), buffers);
        }
        this->files.AddText(isNew ? QStringLiteral("scene.gltf") : QStringLiteral("scene.json"), QJsonDocument(root).toJson());
        if(this->chunk->size > 0)
        {
            this->files.AddData(QStringLiteral("scene.bin"), this->file, *this->chunk);
        }
    }

    NFileReaderPtr file;
    std::shared_ptr<NGltfScene> scene;
    std::optional<NExtent> chunk;
    std::unique_ptr<NPackedReader> reader = std::make_unique<NPackedReader>();
    NModelFiles files{ *this->reader };
    QHash<QString, QString> textures;
    std::shared_ptr<QHash<QString, NSurface>> materials = std::make_shared<QHash<QString, NSurface>>();
    QSet<QString> usedMeshes;
};

}

QStringList NGltfFormat::GetSuffixes() const
{
    return { QStringLiteral("glb"), QStringLiteral("gltf"), QStringLiteral("vrm") };
}

bool NGltfFormat::IsMatch(const NFileReader& file) const
{
    constexpr size_t HEAD_SIZE = 4;
    constexpr size_t TEXT_SIZE = 64 * 1024;
    const QByteArray head = file.Peek(0, HEAD_SIZE);
    bool isMatch = head == "glTF";
    if(!isMatch && (head.trimmed().startsWith('{') || head.startsWith("\xEF\xBB\xBF{")))
    {
        const QByteArray text = file.Peek(0, TEXT_SIZE);
        isMatch = text.contains("\"asset\"") || text.contains("\"bufferViews\"") || text.contains("\"accessors\"");
    }
    return isMatch;
}

NArchiveReaderPtr NGltfFormat::Open(const NFileReaderPtr& file) const
{
    constexpr quint32 JSON = 0x4E4F534A;
    constexpr quint32 BINARY = 0x004E4942;
    constexpr quint64 CHUNK_HEADER_SIZE = 8;
    QByteArray text;
    std::optional<NExtent> chunk;
    if(file->Peek(0, 4) == "glTF")
    {
        NByteParser header(file->ReadBlock(4, HEADER_SIZE - 4 + CHUNK_HEADER_SIZE));
        const quint32 version = header.ReadLe32();
        header.Skip(sizeof(quint32));
        const quint64 size = header.ReadLe32();
        const quint32 type = header.ReadLe32();
        if(size > NDocumentFiles::MAX_SIZE)
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
        const quint64 start = HEADER_SIZE + CHUNK_HEADER_SIZE;
        text = file->ReadBlock(start, size);
        const quint64 end = start + size;
        if(version == 1)
        {
            chunk = NExtent{ end, file->GetSize() - end };
        }
        else if(type != JSON)
        {
            ThrowDamaged();
        }
        else
        {
            chunk = NExtent{ end, 0 };
            const QByteArray next = file->Peek(end, CHUNK_HEADER_SIZE);
            if(next.size() == static_cast<qsizetype>(CHUNK_HEADER_SIZE))
            {
                NByteParser binary(next);
                const quint64 length = binary.ReadLe32();
                const bool isBinary = binary.ReadLe32() == BINARY;
                chunk = NExtent{ end + CHUNK_HEADER_SIZE, isBinary ? std::min(length, file->GetSize() - end - CHUNK_HEADER_SIZE) : 0 };
            }
        }
    }
    else
    {
        text = NDocumentFiles::Read(*file);
        text = text.startsWith("\xEF\xBB\xBF") ? text.sliced(3) : text;
    }
    // The text can be filled up with zeros.
    while(text.endsWith('\0'))
    {
        text.chop(1);
    }
    QJsonParseError error;
    const QJsonDocument document = QJsonDocument::fromJson(text, &error);
    if(error.error != QJsonParseError::NoError || !document.isObject())
    {
        ThrowDamaged();
    }
    NArchiveReaderPtr reader = NGltfReader(file, document.object(), chunk).Read();
    return reader;
}

}
