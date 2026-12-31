#include "NDracoBlock.h"

#include <QtEndian>

#include "NArchiveError.h"
#include "NDracoTopology.h"

namespace NoAdZip
{

namespace
{

constexpr std::array<quint8, 5> MAGIC{ 'D', 'R', 'A', 'C', 'O' };
constexpr int NONE = NDracoTopology::NONE;
constexpr size_t MAX_WIDTH = 16;

using NVector = std::array<qint64, 3>;

[[nodiscard]] NVector Subtract(const NVector& first, const NVector& second)
{
    return { first[0] - second[0], first[1] - second[1], first[2] - second[2] };
}

[[nodiscard]] qint64 Multiply(const NVector& first, const NVector& second)
{
    return first[0] * second[0] + first[1] * second[1] + first[2] * second[2];
}

[[nodiscard]] quint64 FindRoot(quint64 number)
{
    quint64 root = static_cast<quint64>(std::sqrt(static_cast<double>(number)));
    while(root > 0 && root > number / root)
    {
        root--;
    }
    while(root + 1 <= number / (root + 1))
    {
        root++;
    }
    return root;
}

// Names and values that say nothing about the shape
void SkipMetadata(NDracoInput& input, int depth)
{
    constexpr int MAX_DEPTH = 32;
    if(depth > MAX_DEPTH)
    {
        ThrowDamaged();
    }
    const quint32 entryCount = input.ReadCount();
    for(quint32 entry = 0; entry < entryCount; entry++)
    {
        static_cast<void>(input.ReadBytes(input.ReadU8()));
        static_cast<void>(input.ReadBytes(input.ReadNumber()));
    }
    const quint32 childCount = input.ReadCount();
    for(quint32 child = 0; child < childCount; child++)
    {
        static_cast<void>(input.ReadBytes(input.ReadU8()));
        SkipMetadata(input, depth + 1);
    }
}

// Directions are stored as a place on an octahedron that is unfolded to a square.
class NOctahedron final
{
public:
    using NPlace = std::array<int, 2>;

    explicit NOctahedron(int bits)
        : size((1 << bits) - 1)
        , center((this->size - 1) / 2)
    {
    }

    // The place of a direction
    [[nodiscard]] NPlace Fold(NVector direction, bool isFlipped) const
    {
        const qint64 sum = std::abs(direction[0]) + std::abs(direction[1]) + std::abs(direction[2]);
        std::array<int, 3> rounded{ this->center, 0, 0 };
        if(sum != 0)
        {
            rounded[0] = static_cast<int>(direction[0] * this->center / sum);
            rounded[1] = static_cast<int>(direction[1] * this->center / sum);
            rounded[2] = this->center - std::abs(rounded[0]) - std::abs(rounded[1]);
            rounded[2] = direction[2] >= 0 ? rounded[2] : -rounded[2];
        }
        if(isFlipped)
        {
            rounded = { -rounded[0], -rounded[1], -rounded[2] };
        }
        const int last = this->size - 1;
        NPlace place{ rounded[1] + this->center, rounded[2] + this->center };
        if(rounded[0] < 0)
        {
            place[0] = rounded[1] < 0 ? std::abs(rounded[2]) : last - std::abs(rounded[2]);
            place[1] = rounded[2] < 0 ? std::abs(rounded[1]) : last - std::abs(rounded[1]);
        }
        // Places at the border of the square have a twin.
        int& s = place[0];
        int& t = place[1];
        if((s == 0 && t == 0) || (s == 0 && t == last) || (s == last && t == 0))
        {
            s = last;
            t = last;
        }
        else if((s == 0 && t > this->center) || (s == last && t < this->center))
        {
            t = 2 * this->center - t;
        }
        else if((t == last && s < this->center) || (t == 0 && s > this->center))
        {
            s = 2 * this->center - s;
        }
        return place;
    }

    [[nodiscard]] NPlace Correct(const NPlace& predicted, const NPlace& difference) const
    {
        NPlace place{ predicted[0] - this->center, predicted[1] - this->center };
        const bool isInside = std::abs(place[0]) + std::abs(place[1]) <= this->center;
        if(!isInside)
        {
            place = Invert(place);
        }
        const int turns = CountTurns(place);
        place = Turn(place, turns);
        for(size_t axis = 0; axis < place.size(); axis++)
        {
            place[axis] = Wrap(static_cast<int>(static_cast<quint32>(place[axis]) + static_cast<quint32>(difference[axis])));
        }
        place = Turn(place, (4 - turns) % 4);
        if(!isInside)
        {
            place = Invert(place);
        }
        return { place[0] + this->center, place[1] + this->center };
    }

    [[nodiscard]] std::array<float, 3> GetDirection(const NPlace& place) const
    {
        const float scale = 1.0F / static_cast<float>(std::max(this->size - 1, 1));
        const float first = static_cast<float>(place[0]) * scale;
        const float second = static_cast<float>(place[1]) * scale;
        float s = first;
        float t = second;
        float sign = 1;
        const float sum = s + t;
        const float gap = s - t;
        if(sum < 0.5F || sum > 1.5F || gap < -0.5F || gap > 0.5F)
        {
            sign = -1;
            if(sum <= 0.5F)
            {
                s = 0.5F - second;
                t = 0.5F - first;
            }
            else if(sum >= 1.5F)
            {
                s = 1.5F - second;
                t = 1.5F - first;
            }
            else if(gap <= -0.5F)
            {
                s = second - 0.5F;
                t = first + 0.5F;
            }
            else
            {
                s = second + 0.5F;
                t = first - 0.5F;
            }
        }
        const float y = 2 * s - 1;
        const float z = 2 * t - 1;
        const float x = std::min({ 2 * (s + t) - 1, 3 - 2 * (s + t), 2 * (s - t) + 1, 1 - 2 * (s - t) }) * sign;
        const float length = std::sqrt(x * x + y * y + z * z);
        std::array<float, 3> direction{};
        if(length > 0.001F)
        {
            direction = { x / length, y / length, z / length };
        }
        return direction;
    }

private:
    [[nodiscard]] NPlace Invert(const NPlace& place) const
    {
        const bool isPositive = place[0] >= 0 && place[1] >= 0;
        const bool isNegative = place[0] <= 0 && place[1] <= 0;
        std::array<int, 2> signs{ place[0] > 0 ? 1 : -1, place[1] > 0 ? 1 : -1 };
        if(isPositive)
        {
            signs = { 1, 1 };
        }
        else if(isNegative)
        {
            signs = { -1, -1 };
        }
        const int s = 2 * place[0] - signs[0] * this->center;
        const int t = 2 * place[1] - signs[1] * this->center;
        const int direction = signs[0] * signs[1] >= 0 ? -1 : 1;
        return { (direction * t + signs[0] * this->center) / 2, (direction * s + signs[1] * this->center) / 2 };
    }

    [[nodiscard]] static int CountTurns(const NPlace& place)
    {
        const auto [x, y] = place;
        int turns = 0;
        if(x == 0 && y != 0)
        {
            turns = y > 0 ? 3 : 1;
        }
        else if(x > 0)
        {
            turns = y >= 0 ? 2 : 1;
        }
        else if(x < 0)
        {
            turns = y <= 0 ? 0 : 3;
        }
        return turns;
    }

    [[nodiscard]] static NPlace Turn(const NPlace& place, int turns)
    {
        NPlace turned = place;
        for(int turn = 0; turn < turns; turn++)
        {
            turned = { turned[1], -turned[0] };
        }
        return turned;
    }

    [[nodiscard]] int Wrap(int value) const
    {
        int wrapped = value;
        if(value > this->center)
        {
            wrapped = value - this->size;
        }
        else if(value < -this->center)
        {
            wrapped = value + this->size;
        }
        if(wrapped > this->size || wrapped < -this->size)
        {
            ThrowDamaged();
        }
        return wrapped;
    }

    int size;
    int center;
};

// How the values before one tell what it probably is
enum class NScheme : qint8
{
    PLAIN = -2,
    DIFFERENCE = 0,
    PARALLELOGRAM = 1,
    MANY_PARALLELOGRAMS = 4,
    TEXTURE = 5,
    GEOMETRY = 6
};

enum class NType : quint8
{
    INT8 = 1,
    UINT8,
    INT16,
    UINT16,
    INT32,
    UINT32,
    FLOAT32 = 9,
    BOOL = 11
};

enum class NCoding : quint8
{
    RAW,
    INTEGER,
    QUANTIZED,
    DIRECTION
};

// An attribute before its values are turned into floats
struct NStored
{
    NDracoAttribute attribute;
    quint8 dataType = 0;
    bool isNormalized = false;
    NCoding coding = NCoding::RAW;
    size_t width = 0; // of the integers
    std::vector<int> integers;
};

struct NGroup
{
    size_t table = 0;
    NDracoTopology::NOrder order; // empty for meshes without a topology
    size_t valueCount = 0;
    std::vector<NStored> attributes;
};

class NMeshReader final
{
public:
    explicit NMeshReader(std::span<const quint8> data)
        : input(data)
    {
    }

    [[nodiscard]] std::vector<NDracoAttribute> Read()
    {
        constexpr quint8 MAJOR = 2;
        constexpr quint8 MINOR = 2;
        constexpr quint8 MESH = 1;
        constexpr quint16 HAS_METADATA = 0x8000;
        const std::span<const quint8> magic = this->input.ReadBytes(MAGIC.size());
        if(!std::ranges::equal(magic, MAGIC))
        {
            ThrowDamaged();
        }
        const quint8 major = this->input.ReadU8();
        const quint8 minor = this->input.ReadU8();
        const quint8 type = this->input.ReadU8();
        const bool hasTopology = this->input.ReadU8() != 0;
        const quint16 flags = qFromLittleEndian<quint16>(this->input.ReadBytes(sizeof(quint16)).data());
        if(major != MAJOR || minor != MINOR || type != MESH)
        {
            ThrowUnsupported(QStringLiteral("Draco %1.%2").arg(major).arg(minor));
        }
        if((flags & HAS_METADATA) != 0)
        {
            const quint32 count = this->input.ReadCount();
            for(quint32 index = 0; index < count; index++)
            {
                static_cast<void>(this->input.ReadCount());
                SkipMetadata(this->input, 0);
            }
            SkipMetadata(this->input, 0);
        }
        if(hasTopology)
        {
            this->topology.emplace(this->input);
        }
        else
        {
            ReadIndices();
        }
        ReadGroups();
        std::vector<NDracoAttribute> attributes = Finish();
        return attributes;
    }

private:
    void ReadIndices()
    {
        constexpr quint8 PACKED = 0;
        const size_t count = size_t{ this->input.ReadCount() } * 3;
        this->pointCount = this->input.ReadCount();
        const quint8 method = this->input.ReadU8();
        if(method == PACKED)
        {
            quint32 last = 0;
            for(const quint32 symbol : this->input.ReadSymbols(count, 1))
            {
                last += (symbol & 1) != 0 ? 0U - (symbol >> 1) : symbol >> 1;
                this->indices.push_back(last);
            }
        }
        else
        {
            constexpr quint32 MAX_VARIABLE = 1 << 21;
            for(size_t index = 0; index < count; index++)
            {
                quint32 value = 0;
                if(this->pointCount <= std::numeric_limits<quint8>::max())
                {
                    value = this->input.ReadU8();
                }
                else if(this->pointCount <= std::numeric_limits<quint16>::max())
                {
                    value = qFromLittleEndian<quint16>(this->input.ReadBytes(sizeof(quint16)).data());
                }
                else if(this->pointCount < MAX_VARIABLE)
                {
                    value = static_cast<quint32>(this->input.ReadNumber());
                }
                else
                {
                    value = this->input.ReadU32();
                }
                this->indices.push_back(value);
            }
        }
        if(!this->indices.empty() && std::ranges::max(this->indices) >= this->pointCount)
        {
            ThrowDamaged();
        }
    }

    void ReadGroups()
    {
        const size_t count = this->input.ReadU8();
        std::vector<bool> isByDegree(count);
        this->groups.resize(count);
        if(this->topology)
        {
            for(size_t index = 0; index < count; index++)
            {
                const qint8 seams = static_cast<qint8>(this->input.ReadU8());
                const bool isByCorner = this->input.ReadU8() != 0;
                isByDegree[index] = this->input.ReadU8() != 0;
                if(isByCorner && (seams < 0 || static_cast<size_t>(seams) >= this->topology->GetSeamTableCount()))
                {
                    ThrowDamaged();
                }
                this->groups[index].table = isByCorner ? static_cast<size_t>(seams) + 1 : 0;
            }
        }
        for(NGroup& group : this->groups)
        {
            ReadAttributes(group);
        }
        for(size_t index = 0; index < count; index++)
        {
            NGroup& group = this->groups[index];
            group.valueCount = this->pointCount;
            if(this->topology)
            {
                group.order = this->topology->MakeOrder(group.table, isByDegree[index]);
                group.valueCount = group.order.corners.size();
            }
            for(NStored& stored : group.attributes)
            {
                ReadValues(group, stored);
            }
            for(NStored& stored : group.attributes)
            {
                MakeFloats(stored);
            }
        }
    }

    void ReadAttributes(NGroup& group)
    {
        constexpr size_t MAX_ATTRIBUTES = 64;
        const quint32 count = this->input.ReadCount();
        if(count > MAX_ATTRIBUTES)
        {
            ThrowDamaged();
        }
        group.attributes.resize(count);
        for(NStored& stored : group.attributes)
        {
            stored.attribute.kind = static_cast<NDracoAttribute::NKind>(std::min<quint8>(this->input.ReadU8(), static_cast<quint8>(NDracoAttribute::NKind::OTHER)));
            stored.dataType = this->input.ReadU8();
            stored.attribute.width = this->input.ReadU8();
            stored.isNormalized = this->input.ReadU8() != 0;
            stored.attribute.id = static_cast<quint32>(this->input.ReadNumber());
            stored.width = stored.attribute.width;
            if(stored.width == 0 || stored.width > MAX_WIDTH)
            {
                ThrowDamaged();
            }
        }
        for(NStored& stored : group.attributes)
        {
            const quint8 coding = this->input.ReadU8();
            if(coding > static_cast<quint8>(NCoding::DIRECTION))
            {
                ThrowDamaged();
            }
            stored.coding = static_cast<NCoding>(coding);
            if(stored.coding == NCoding::DIRECTION)
            {
                if(stored.width != 3)
                {
                    ThrowDamaged();
                }
                stored.width = 2;
            }
        }
    }

    // The integers of an attribute: what a prediction from the values before them says, plus a difference
    void ReadValues(const NGroup& group, NStored& stored)
    {
        if(stored.coding == NCoding::RAW)
        {
            ReadRaw(group, stored);
            return;
        }
        const NScheme scheme = static_cast<NScheme>(this->input.ReadU8());
        constexpr quint8 WRAP = 1;
        constexpr quint8 OCTAHEDRON = 3;
        const quint8 transform = scheme == NScheme::PLAIN ? 0 : this->input.ReadU8();
        const size_t count = group.valueCount * stored.width;
        if(this->input.ReadU8() != 0)
        {
            for(const quint32 symbol : this->input.ReadSymbols(count, stored.width))
            {
                stored.integers.push_back(static_cast<int>(symbol));
            }
        }
        else
        {
            const size_t size = this->input.ReadU8();
            if(size > sizeof(quint32))
            {
                ThrowDamaged();
            }
            const std::span<const quint8> bytes = this->input.ReadBytes(count * size);
            for(size_t index = 0; index < count; index++)
            {
                quint32 value = 0;
                std::memcpy(&value, bytes.data() + index * size, size);
                stored.integers.push_back(static_cast<int>(qFromLittleEndian(value)));
            }
        }
        if(transform != OCTAHEDRON)
        {
            for(int& value : stored.integers)
            {
                const quint32 symbol = static_cast<quint32>(value);
                value = static_cast<int>((symbol & 1) != 0 ? ~(symbol >> 1) : symbol >> 1);
            }
        }
        if(scheme == NScheme::PLAIN)
        {
            return;
        }
        const bool isValid = scheme == NScheme::DIFFERENCE || (this->topology && (scheme == NScheme::PARALLELOGRAM || scheme == NScheme::MANY_PARALLELOGRAMS || (scheme == NScheme::TEXTURE && stored.width == 2) || (scheme == NScheme::GEOMETRY && transform == OCTAHEDRON)));
        if(!isValid || (transform != WRAP && (transform != OCTAHEDRON || stored.width != 2)))
        {
            ThrowUnsupported(QStringLiteral("Draco"));
        }

        switch(scheme)
        {
        case NScheme::MANY_PARALLELOGRAMS:
            ReadCreases();
            break;
        case NScheme::TEXTURE:
            ReadOrientations();
            break;
        default:
            break;
        }
        std::optional<NOctahedron> octahedron;
        if(transform == OCTAHEDRON)
        {
            const int size = static_cast<int>(this->input.ReadU32());
            static_cast<void>(this->input.ReadU32());
            constexpr int MAX_BITS = 30;
            const int bits = static_cast<int>(std::bit_width(static_cast<quint32>(size)));
            if(bits < 2 || bits > MAX_BITS)
            {
                ThrowDamaged();
            }
            octahedron.emplace(bits);
        }
        else
        {
            this->smallest = static_cast<int>(this->input.ReadU32());
            this->largest = static_cast<int>(this->input.ReadU32());
            if(this->smallest > this->largest)
            {
                ThrowDamaged();
            }
        }
        std::optional<NDracoFlags> flips;
        if(scheme == NScheme::GEOMETRY || scheme == NScheme::TEXTURE)
        {
            FindPositions();
        }
        if(scheme == NScheme::GEOMETRY)
        {
            flips.emplace(this->input);
        }

        std::array<int, MAX_WIDTH> predicted{};
        for(size_t entry = 0; entry < group.valueCount; entry++)
        {
            int* const values = stored.integers.data() + entry * stored.width;
            bool isPredicted = false;
            switch(scheme)
            {
            case NScheme::PARALLELOGRAM:
                isPredicted = entry > 0 && PredictParallelogram(group, stored, entry, group.order.corners[entry], predicted.data());
                break;
            case NScheme::MANY_PARALLELOGRAMS:
                isPredicted = entry > 0 && PredictMany(group, stored, entry, predicted.data());
                break;
            case NScheme::TEXTURE:
                isPredicted = PredictTexture(group, stored, entry, predicted.data());
                break;
            case NScheme::GEOMETRY:
            {
                const NVector direction = PredictNormal(group, group.order.corners[entry]);
                const NOctahedron::NPlace place = octahedron->Fold(direction, flips->Read());
                std::ranges::copy(place, predicted.begin());
                isPredicted = true;
                break;
            }
            default:
                break;
            }
            if(!isPredicted)
            {
                for(size_t index = 0; index < stored.width; index++)
                {
                    predicted[index] = entry == 0 ? 0 : *(values - stored.width + index);
                }
            }
            if(octahedron)
            {
                const NOctahedron::NPlace place = octahedron->Correct({ predicted[0], predicted[1] }, { values[0], values[1] });
                std::ranges::copy(place, values);
            }
            else
            {
                Wrap(predicted.data(), values, stored.width);
            }
        }
    }

    void Wrap(const int* predicted, int* values, size_t width) const
    {
        const qint64 range = qint64{ this->largest } - this->smallest + 1;
        for(size_t index = 0; index < width; index++)
        {
            qint64 value = qint64{ std::clamp(predicted[index], this->smallest, this->largest) } + values[index];
            if(value > this->largest)
            {
                value -= range;
            }
            else if(value < this->smallest)
            {
                value += range;
            }
            values[index] = static_cast<int>(value);
        }
    }

    // The points of the shape, which tell something about the other attributes
    void FindPositions()
    {
        constexpr int LOWEST = -(1 << 29);
        constexpr int HIGHEST = 1 << 30; // so that products of three distances fit into 64 bits
        for(const NGroup& group : this->groups)
        {
            for(const NStored& stored : group.attributes)
            {
                const bool isKnown = stored.attribute.kind == NDracoAttribute::NKind::POSITION && stored.width == 3 && group.table == 0 && group.valueCount > 0 && stored.integers.size() == group.valueCount * 3;
                if(isKnown && std::ranges::min(stored.integers) >= LOWEST && std::ranges::max(stored.integers) <= HIGHEST)
                {
                    this->shape = &group;
                    this->shapePoints = &stored.integers;
                    return;
                }
            }
        }
        ThrowDamaged();
    }

    [[nodiscard]] NVector GetPosition(int corner) const
    {
        const size_t start = GetEntry(*this->shape, corner) * 3;
        const std::vector<int>& points = *this->shapePoints;
        return { points[start], points[start + 1], points[start + 2] };
    }

    [[nodiscard]] size_t GetEntry(const NGroup& group, int corner) const
    {
        const int vertex = this->topology->GetTable(group.table).vertices[static_cast<size_t>(corner)];
        return static_cast<size_t>(group.order.values[static_cast<size_t>(vertex)]);
    }

    // The triangle across the edge, mirrored
    [[nodiscard]] bool PredictParallelogram(const NGroup& group, const NStored& stored, size_t entry, int corner, int* out) const
    {
        const int opposite = this->topology->Opposite(this->topology->GetTable(group.table), corner);
        if(opposite == NONE)
        {
            return false;
        }
        const size_t far = GetEntry(group, opposite);
        const size_t next = GetEntry(group, NDracoTopology::Next(opposite));
        const size_t previous = GetEntry(group, NDracoTopology::Previous(opposite));
        const bool isKnown = far < entry && next < entry && previous < entry;
        for(size_t index = 0; isKnown && index < stored.width; index++)
        {
            const auto get = [&stored, index](size_t from)
            {
                return static_cast<quint32>(stored.integers[from * stored.width + index]);
            };
            out[index] = static_cast<int>(get(next) + get(previous) - get(far));
        }
        return isKnown;
    }

    void ReadCreases()
    {
        for(std::vector<bool>& list : this->creases)
        {
            const quint32 count = this->input.ReadCount();
            list.clear();
            if(count > 0)
            {
                NDracoFlags flags(this->input);
                for(quint32 index = 0; index < count; index++)
                {
                    list.push_back(flags.Read());
                }
            }
        }
        this->creasePlaces.fill(0);
    }

    [[nodiscard]] bool PredictMany(const NGroup& group, const NStored& stored, size_t entry, int* out)
    {
        std::array<std::array<int, MAX_WIDTH>, MAX_PARALLELOGRAMS> found{};
        const NDracoTopology::NTable& table = this->topology->GetTable(group.table);
        const int start = group.order.corners[entry];
        size_t count = 0;
        bool isLeft = true;
        int corner = start;
        while(corner != NONE)
        {
            if(PredictParallelogram(group, stored, entry, corner, found[count].data()))
            {
                count++;
                if(count == found.size())
                {
                    break;
                }
            }
            corner = isLeft ? this->topology->SwingLeft(table, corner) : this->topology->SwingRight(table, corner);
            if(corner == start)
            {
                break;
            }
            if(corner == NONE && isLeft)
            {
                isLeft = false;
                corner = this->topology->SwingRight(table, start);
            }
        }
        std::array<quint32, MAX_WIDTH> sums{};
        int used = 0;
        for(size_t item = 0; item < count; item++)
        {
            const std::vector<bool>& list = this->creases[count - 1];
            size_t& place = this->creasePlaces[count - 1];
            if(place >= list.size())
            {
                ThrowDamaged();
            }
            if(list[place++])
            {
                continue;
            }
            used++;
            for(size_t index = 0; index < stored.width; index++)
            {
                sums[index] += static_cast<quint32>(found[item][index]);
            }
        }
        for(size_t index = 0; used > 0 && index < stored.width; index++)
        {
            out[index] = static_cast<int>(sums[index]) / used;
        }
        return used > 0;
    }

    void ReadOrientations()
    {
        const quint32 count = this->input.ReadU32();
        if(count > this->topology->GetCornerCount())
        {
            ThrowDamaged();
        }
        NDracoFlags flags(this->input);
        this->orientations.clear();
        bool last = true;
        for(quint32 index = 0; index < count; index++)
        {
            last = flags.Read() ? last : !last;
            this->orientations.push_back(last);
        }
    }

    // The texture usually lies on the triangle without being stretched. All steps wrap around like the ones of the encoder.
    [[nodiscard]] bool PredictTexture(const NGroup& group, const NStored& stored, size_t entry, int* out)
    {
        const int corner = group.order.corners[entry];
        const int nextCorner = NDracoTopology::Next(corner);
        const int previousCorner = NDracoTopology::Previous(corner);
        const size_t next = GetEntry(group, nextCorner);
        const size_t previous = GetEntry(group, previousCorner);
        const auto get = [&stored](size_t from, size_t axis)
        {
            return qint64{ stored.integers[from * 2 + axis] };
        };
        if(next >= entry || previous >= entry)
        {
            // The previous corner does not count here, even if it is known.
            const size_t source = next < entry ? next : entry - 1;
            for(size_t axis = 0; axis < 2; axis++)
            {
                out[axis] = entry > 0 ? static_cast<int>(get(source, axis)) : 0;
            }
            return true;
        }
        const std::array<qint64, 2> start{ get(next, 0), get(next, 1) };
        const std::array<qint64, 2> end{ get(previous, 0), get(previous, 1) };
        const NVector origin = GetPosition(nextCorner);
        const NVector edge = Subtract(GetPosition(previousCorner), origin);
        const NVector side = Subtract(GetPosition(corner), origin);
        const qint64 length = Multiply(edge, edge);
        if(start == end || length == 0)
        {
            out[0] = static_cast<int>(start == end ? end[0] : start[0]);
            out[1] = static_cast<int>(start == end ? end[1] : start[1]);
            return true;
        }
        const qint64 along = Multiply(side, edge);
        constexpr qint64 MAX_FACTOR = std::numeric_limits<qint32>::max();
        const std::array<qint64, 2> change{ end[0] - start[0], end[1] - start[1] };
        NVector height{};
        quint64 heightSquare = 0;
        for(size_t axis = 0; axis < height.size(); axis++)
        {
            const qint64 product = static_cast<qint64>(static_cast<quint64>(edge[axis]) * static_cast<quint64>(along));
            const qint64 moved = product / length;
            if(moved > MAX_FACTOR || moved < -MAX_FACTOR)
            {
                ThrowDamaged();
            }
            height[axis] = side[axis] - moved;
            heightSquare += static_cast<quint64>(height[axis]) * static_cast<quint64>(height[axis]);
        }
        const quint64 across = FindRoot(heightSquare * static_cast<quint64>(length));
        if(this->orientations.empty())
        {
            ThrowDamaged();
        }
        const bool isPositive = this->orientations.back();
        this->orientations.pop_back();
        const std::array<quint64, 2> turned{ static_cast<quint64>(change[1]) * across, static_cast<quint64>(-change[0]) * across };
        for(size_t axis = 0; axis < 2; axis++)
        {
            const quint64 base = static_cast<quint64>(start[axis]) * static_cast<quint64>(length) + static_cast<quint64>(change[axis]) * static_cast<quint64>(along);
            const quint64 sum = isPositive ? base + turned[axis] : base - turned[axis];
            out[axis] = static_cast<int>(static_cast<qint64>(sum) / length);
        }
        return true;
    }

    // The normal of the triangles around a corner, which count by their area
    [[nodiscard]] NVector PredictNormal(const NGroup& group, int start) const
    {
        const NDracoTopology::NTable& table = this->topology->GetTable(group.table);
        const NVector center = GetPosition(start);
        std::array<quint64, 3> sum{};
        bool isLeft = true;
        int corner = start;
        while(corner != NONE)
        {
            const NVector next = Subtract(GetPosition(NDracoTopology::Next(corner)), center);
            const NVector previous = Subtract(GetPosition(NDracoTopology::Previous(corner)), center);
            for(size_t axis = 0; axis < sum.size(); axis++)
            {
                const size_t first = (axis + 1) % 3;
                const size_t second = (axis + 2) % 3;
                sum[axis] += static_cast<quint64>(next[first]) * static_cast<quint64>(previous[second]) - static_cast<quint64>(next[second]) * static_cast<quint64>(previous[first]);
            }
            corner = isLeft ? this->topology->SwingLeft(table, corner) : this->topology->SwingRight(table, corner);
            if(corner == start)
            {
                break;
            }
            if(corner == NONE && isLeft)
            {
                isLeft = false;
                corner = this->topology->SwingRight(table, start);
            }
        }
        constexpr quint64 LIMIT = 1ULL << 29;
        constexpr qint64 MAX_SIDE = 1LL << 31;
        NVector normal{};
        quint64 total = 0;
        for(size_t axis = 0; axis < sum.size(); axis++)
        {
            normal[axis] = static_cast<qint64>(sum[axis]);
            total += normal[axis] < 0 ? 0 - sum[axis] : sum[axis];
        }
        if(total > LIMIT)
        {
            for(qint64& value : normal)
            {
                value /= static_cast<qint64>(total / LIMIT);
            }
        }
        for(qint64& value : normal)
        {
            value = std::clamp<qint64>(value, -MAX_SIDE, MAX_SIDE); // only damaged files are larger
        }
        return normal;
    }

    void ReadRaw(const NGroup& group, NStored& stored)
    {
        const size_t count = group.valueCount * stored.width;
        const auto read = [this, count, &stored]<typename TNumber>(TNumber)
        {
            const std::span<const quint8> bytes = this->input.ReadBytes(count * sizeof(TNumber));
            for(size_t index = 0; index < count; index++)
            {
                stored.attribute.values.push_back(static_cast<float>(qFromLittleEndian<TNumber>(bytes.data() + index * sizeof(TNumber))));
            }
        };
        switch(static_cast<NType>(stored.dataType))
        {
        case NType::INT8:
            read(qint8{});
            break;
        case NType::UINT8:
        case NType::BOOL:
            read(quint8{});
            break;
        case NType::INT16:
            read(qint16{});
            break;
        case NType::UINT16:
            read(quint16{});
            break;
        case NType::INT32:
            read(qint32{});
            break;
        case NType::UINT32:
            read(quint32{});
            break;
        case NType::FLOAT32:
            read(float{});
            break;
        default:
            ThrowUnsupported(QStringLiteral("Draco"));
        }
    }

    void MakeFloats(NStored& stored)
    {
        constexpr quint8 MAX_BITS = 30;
        std::vector<float>& values = stored.attribute.values;
        if(stored.coding == NCoding::DIRECTION)
        {
            const quint8 bits = this->input.ReadU8();
            if(bits < 2 || bits > MAX_BITS)
            {
                ThrowDamaged();
            }
            const NOctahedron octahedron(bits);
            values.reserve(stored.integers.size() / 2 * 3);
            for(size_t index = 0; index + 1 < stored.integers.size(); index += 2)
            {
                const std::array<float, 3> direction = octahedron.GetDirection({ stored.integers[index], stored.integers[index + 1] });
                values.insert(values.end(), direction.begin(), direction.end());
            }
        }
        else if(stored.coding == NCoding::QUANTIZED)
        {
            std::array<float, MAX_WIDTH> lowest{};
            for(size_t index = 0; index < stored.width; index++)
            {
                lowest[index] = this->input.ReadFloat();
            }
            const float range = this->input.ReadFloat();
            const quint8 bits = this->input.ReadU8();
            if(bits == 0 || bits > MAX_BITS)
            {
                ThrowDamaged();
            }
            const float step = range / static_cast<float>((1U << bits) - 1);
            values.reserve(stored.integers.size());
            for(size_t index = 0; index < stored.integers.size(); index++)
            {
                values.push_back(static_cast<float>(stored.integers[index]) * step + lowest[index % stored.width]);
            }
        }
        else if(stored.coding == NCoding::INTEGER)
        {
            values.assign(stored.integers.begin(), stored.integers.end());
        }
        if(stored.isNormalized)
        {
            // By the types with 8 and 16 bits. The other ones do not occur.
            constexpr std::array<float, 5> LARGEST{ 1, 127, 255, 32767, 65535 };
            const float largest = stored.dataType < LARGEST.size() ? LARGEST[stored.dataType] : 1.0F;
            for(float& value : values)
            {
                value /= largest;
            }
        }
    }

    [[nodiscard]] std::vector<NDracoAttribute> Finish()
    {
        std::vector<NDracoAttribute> attributes;
        for(NGroup& group : this->groups)
        {
            for(NStored& stored : group.attributes)
            {
                std::vector<quint32>& corners = stored.attribute.corners;
                corners = this->indices;
                for(size_t corner = 0; this->topology && corner < this->topology->GetCornerCount(); corner++)
                {
                    corners.push_back(static_cast<quint32>(GetEntry(group, static_cast<int>(corner))));
                }
                attributes.push_back(std::move(stored.attribute));
            }
        }
        return attributes;
    }

    static constexpr size_t MAX_PARALLELOGRAMS = 4;

    NDracoInput input;
    std::optional<NDracoTopology> topology;
    std::vector<quint32> indices; // without a topology
    size_t pointCount = 0;
    std::vector<NGroup> groups;
    const NGroup* shape = nullptr;
    const std::vector<int>* shapePoints = nullptr;
    int smallest = 0;
    int largest = 0;
    std::array<std::vector<bool>, MAX_PARALLELOGRAMS> creases;
    std::array<size_t, MAX_PARALLELOGRAMS> creasePlaces{};
    std::vector<bool> orientations;
};

}

bool NDracoBlock::IsMatch(std::span<const quint8> head)
{
    const bool isMatch = head.size() >= MAGIC.size() && std::ranges::equal(head.first(MAGIC.size()), MAGIC);
    return isMatch;
}

std::vector<NDracoAttribute> NDracoBlock::Decode(std::span<const quint8> data)
{
    std::vector<NDracoAttribute> attributes = NMeshReader(data).Read();
    return attributes;
}

}
