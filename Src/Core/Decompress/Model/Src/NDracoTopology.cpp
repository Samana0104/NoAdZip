#include "NDracoTopology.h"

#include "NArchiveError.h"

namespace NoAdZip
{

// The symbols say how each triangle is connected to the ones before it.
class NDracoTopology::NSymbols final
{
public:
    NSymbols(NDracoInput& input, bool isByValence)
        : isByValence(isByValence)
    {
        if(!isByValence)
        {
            this->bits.emplace(input.ReadBytes(input.ReadNumber()));
        }
    }

    // The lists come after the other data.
    void ReadLists(NDracoInput& input, int maxVertices)
    {
        if(!this->isByValence)
        {
            return;
        }
        this->valences.assign(static_cast<size_t>(maxVertices), 0);
        for(std::vector<quint32>& list : this->lists)
        {
            const quint32 count = input.ReadCount();
            if(count > 0)
            {
                list = input.ReadSymbols(count, 1);
            }
        }
    }

    [[nodiscard]] NSymbol Read()
    {
        NSymbol symbol = NSymbol::CENTER;
        if(!this->isByValence)
        {
            symbol = this->bits->Read(1) == 0 ? NSymbol::CENTER : static_cast<NSymbol>(this->bits->Read(2) + 1);
        }
        else if(this->list == NONE)
        {
            symbol = NSymbol::END;
        }
        else
        {
            std::vector<quint32>& symbols = this->lists[static_cast<size_t>(this->list)];
            if(symbols.empty() || symbols.back() > static_cast<quint32>(NSymbol::END))
            {
                ThrowDamaged();
            }
            symbol = static_cast<NSymbol>(symbols.back());
            symbols.pop_back();
        }
        return symbol;
    }

    // How many triangles meet at the corners decides which list has the next symbol.
    void Count(const std::array<int, 3>& vertices, const std::array<int, 3>& added)
    {
        if(!this->isByValence)
        {
            return;
        }
        for(size_t index = 0; index < vertices.size(); index++)
        {
            this->valences[static_cast<size_t>(vertices[index])] += added[index];
        }
        this->list = std::clamp(this->valences[static_cast<size_t>(vertices[1])], MIN_VALENCE, MAX_VALENCE) - MIN_VALENCE;
    }

    void Merge(int from, int to)
    {
        if(this->isByValence)
        {
            this->valences[static_cast<size_t>(to)] += this->valences[static_cast<size_t>(from)];
        }
    }

private:
    static constexpr int MIN_VALENCE = 2;
    static constexpr int MAX_VALENCE = 7;

    bool isByValence;
    std::optional<NDracoBits> bits;
    std::array<std::vector<quint32>, MAX_VALENCE - MIN_VALENCE + 1> lists;
    std::vector<int> valences;
    int list = NONE;
};

// Visits the triangles in the way the encoder did.
class NDracoTopology::NOrderMaker final
{
public:
    NOrderMaker(const NDracoTopology& topology, const NTable& table)
        : topology(topology)
        , table(table)
        , visitedFaces(table.vertices.size() / 3)
        , visitedVertices(table.leftCorners.size())
        , degrees(table.leftCorners.size())
    {
        this->order.values.assign(table.leftCorners.size(), 0);
        this->order.corners.reserve(table.leftCorners.size());
    }

    [[nodiscard]] NOrder Make(bool isByDegree)
    {
        for(size_t face = 0; face < this->visitedFaces.size(); face++)
        {
            const int corner = static_cast<int>(face * 3);
            if(isByDegree)
            {
                VisitByDegree(corner);
            }
            else if(!this->visitedFaces[face])
            {
                VisitDeep(corner);
            }
        }
        return std::move(this->order);
    }

private:
    [[nodiscard]] bool IsDone(int corner) const
    {
        return corner == NONE || this->visitedFaces[static_cast<size_t>(corner / 3)];
    }

    // Returns true if the vertex is new.
    bool VisitVertex(int corner)
    {
        const size_t vertex = static_cast<size_t>(this->table.vertices[static_cast<size_t>(corner)]);
        const bool isNew = !this->visitedVertices[vertex];
        if(isNew)
        {
            this->visitedVertices[vertex] = true;
            this->order.values[vertex] = static_cast<int>(this->order.corners.size());
            this->order.corners.push_back(corner);
        }
        return isNew;
    }

    [[nodiscard]] bool IsOnBorder(int corner) const
    {
        const int left = this->table.leftCorners[static_cast<size_t>(this->table.vertices[static_cast<size_t>(corner)])];
        bool isOnBorder = true;
        if(left != NONE && this->table.seams.empty())
        {
            isOnBorder = this->topology.SwingLeft(this->table, left) == NONE;
        }
        else if(left != NONE)
        {
            isOnBorder = this->table.seamVertices[static_cast<size_t>(this->topology.tables.front().vertices[static_cast<size_t>(left)])];
        }
        return isOnBorder;
    }

    void VisitDeep(int start)
    {
        VisitVertex(Next(start));
        VisitVertex(Previous(start));
        std::vector<int> stack{ start };
        while(!stack.empty())
        {
            int corner = stack.back();
            if(IsDone(corner))
            {
                stack.pop_back();
                continue;
            }
            while(true)
            {
                this->visitedFaces[static_cast<size_t>(corner / 3)] = true;
                const int right = this->topology.Opposite(this->table, Next(corner));
                if(VisitVertex(corner) && !IsOnBorder(corner))
                {
                    if(right == NONE)
                    {
                        ThrowDamaged();
                    }
                    corner = right;
                    continue;
                }
                const int left = this->topology.Opposite(this->table, Previous(corner));
                if(!IsDone(right) && !IsDone(left))
                {
                    stack.back() = left;
                    stack.push_back(right);
                    break;
                }
                if(IsDone(right) && IsDone(left))
                {
                    stack.pop_back();
                    break;
                }
                corner = IsDone(right) ? left : right;
            }
        }
    }

    [[nodiscard]] size_t GetPriority(int corner)
    {
        const size_t vertex = static_cast<size_t>(this->table.vertices[static_cast<size_t>(corner)]);
        size_t priority = 0;
        if(!this->visitedVertices[vertex])
        {
            this->degrees[vertex]++;
            priority = this->degrees[vertex] > 1 ? 1 : 2;
        }
        return priority;
    }

    void VisitByDegree(int start)
    {
        std::array<std::vector<int>, 3> stacks;
        size_t best = 0;
        stacks[0].push_back(start);
        VisitVertex(Next(start));
        VisitVertex(Previous(start));
        VisitVertex(start);
        const auto push = [&stacks, &best](int corner, size_t priority)
        {
            stacks[priority].push_back(corner);
            best = std::min(best, priority);
        };
        while(true)
        {
            while(best < stacks.size() && stacks[best].empty())
            {
                best++;
            }
            if(best == stacks.size())
            {
                break;
            }
            int corner = stacks[best].back();
            stacks[best].pop_back();
            while(!IsDone(corner))
            {
                this->visitedFaces[static_cast<size_t>(corner / 3)] = true;
                VisitVertex(corner);
                const int right = this->topology.Opposite(this->table, Next(corner));
                const int left = this->topology.Opposite(this->table, Previous(corner));
                const bool isRightDone = IsDone(right);
                corner = NONE;
                if(!IsDone(left))
                {
                    const size_t priority = GetPriority(left);
                    if(isRightDone && priority <= best)
                    {
                        corner = left;
                        continue;
                    }
                    push(left, priority);
                }
                if(!isRightDone)
                {
                    const size_t priority = GetPriority(right);
                    if(priority <= best)
                    {
                        corner = right;
                        continue;
                    }
                    push(right, priority);
                }
            }
        }
    }

    const NDracoTopology& topology;
    const NTable& table;
    std::vector<bool> visitedFaces;
    std::vector<bool> visitedVertices;
    std::vector<int> degrees;
    NOrder order;
};

NDracoTopology::NDracoTopology(NDracoInput& input)
{
    constexpr quint8 STANDARD = 0;
    constexpr quint8 BY_VALENCE = 2;
    const quint8 kind = input.ReadU8();
    const quint32 encodedVertices = input.ReadCount();
    this->maxFaces = input.ReadCount();
    const size_t seamCount = input.ReadU8();
    const quint32 symbolCount = input.ReadCount();
    const quint32 splitCount = input.ReadCount();
    if(kind != STANDARD && kind != BY_VALENCE)
    {
        ThrowUnsupported(QStringLiteral("Draco"));
    }
    if(symbolCount > this->maxFaces || encodedVertices > this->maxFaces * 3 || splitCount > symbolCount)
    {
        ThrowDamaged();
    }
    this->maxVertices = static_cast<int>(encodedVertices + splitCount);

    ReadSplits(input);
    NSymbols symbols(input, kind == BY_VALENCE);
    NDracoFlags startFaces(input);
    std::vector<NDracoFlags> seamFlags;
    for(size_t index = 0; index < seamCount; index++)
    {
        seamFlags.emplace_back(input);
    }
    symbols.ReadLists(input, this->maxVertices);

    for(quint32 number = 0; number < symbolCount; number++)
    {
        AddFace(symbols.Read(), number, symbolCount, symbols);
    }
    while(!this->active.empty())
    {
        const int corner = this->active.back();
        this->active.pop_back();
        if(startFaces.Read())
        {
            AddStartFace(corner);
        }
    }
    if(this->opposites.size() != this->maxFaces * 3)
    {
        ThrowDamaged();
    }

    // The leftmost corner of each vertex that lies at a border
    NTable& shape = this->tables.front();
    for(int& corner : shape.leftCorners)
    {
        const int first = corner;
        for(int step = SwingLeft(shape, first); first != NONE && step != NONE && step != first; step = SwingLeft(shape, step))
        {
            corner = step;
        }
        const bool isClosed = first != NONE && corner != first && SwingLeft(shape, corner) == first;
        corner = isClosed ? first : corner;
    }
    ReadSeams(seamFlags);
}

size_t NDracoTopology::GetCornerCount() const
{
    return this->opposites.size();
}

size_t NDracoTopology::GetSeamTableCount() const
{
    return this->tables.size() - 1;
}

const NDracoTopology::NTable& NDracoTopology::GetTable(size_t table) const
{
    return this->tables.at(table);
}

NDracoTopology::NOrder NDracoTopology::MakeOrder(size_t table, bool isByDegree) const
{
    NOrder order = NOrderMaker(*this, this->tables.at(table)).Make(isByDegree);
    return order;
}

int NDracoTopology::Next(int corner)
{
    int next = corner;
    if(corner != NONE)
    {
        next = corner % 3 == 2 ? corner - 2 : corner + 1;
    }
    return next;
}

int NDracoTopology::Previous(int corner)
{
    int previous = corner;
    if(corner != NONE)
    {
        previous = corner % 3 == 0 ? corner + 2 : corner - 1;
    }
    return previous;
}

int NDracoTopology::Opposite(const NTable& table, int corner) const
{
    const bool isSplit = corner == NONE || (!table.seams.empty() && table.seams[static_cast<size_t>(corner)]);
    return isSplit ? NONE : this->opposites[static_cast<size_t>(corner)];
}

int NDracoTopology::SwingLeft(const NTable& table, int corner) const
{
    const int left = Next(Opposite(table, Next(corner)));
    return left;
}

int NDracoTopology::SwingRight(const NTable& table, int corner) const
{
    const int right = Previous(Opposite(table, Previous(corner)));
    return right;
}

void NDracoTopology::ReadSplits(NDracoInput& input)
{
    const quint32 count = input.ReadCount();
    quint32 last = 0;
    for(quint32 index = 0; index < count; index++)
    {
        NSplit split;
        split.source = last + input.ReadCount();
        const quint32 distance = input.ReadCount();
        if(distance > split.source)
        {
            ThrowDamaged();
        }
        split.target = split.source - distance;
        last = split.source;
        this->splits.push_back(split);
    }
    if(count > 0)
    {
        NDracoBits bits(input.GetRest());
        for(NSplit& split : this->splits)
        {
            split.isRight = bits.Read(1) != 0;
        }
        static_cast<void>(input.ReadBytes(bits.GetUsedBytes()));
    }
}

void NDracoTopology::AddFace(NSymbol symbol, quint32 number, quint32 symbolCount, NSymbols& symbols)
{
    const int corner = static_cast<int>(this->opposites.size());
    this->opposites.insert(this->opposites.end(), 3, NONE);
    std::vector<int>& vertices = this->tables.front().vertices;
    vertices.insert(vertices.end(), 3, NONE);
    if(symbol != NSymbol::END && this->active.empty())
    {
        ThrowDamaged();
    }
    const auto getVertex = [&vertices](int from)
    {
        return vertices[static_cast<size_t>(from)];
    };
    const auto setFace = [this, corner](const std::array<int, 3>& face)
    {
        for(int index = 0; index < 3; index++)
        {
            SetVertex(corner + index, face[static_cast<size_t>(index)]);
        }
    };
    bool canSplit = true;
    switch(symbol)
    {
    case NSymbol::CENTER:
    {
        const int first = this->active.back();
        int second = Previous(first);
        while(GetOpposite(second) != NONE)
        {
            second = Previous(GetOpposite(second));
            if(second == Previous(first))
            {
                ThrowDamaged();
            }
        }
        const std::array<int, 3> face{ getVertex(Next(first)), getVertex(Next(second)), getVertex(Previous(first)) };
        Connect(first, corner + 1);
        Connect(second, corner + 2);
        this->active.back() = corner;
        symbols.Count(face, { 0, 1, 1 });
        setFace(face);
        canSplit = false;
        break;
    }
    case NSymbol::SPLIT:
    {
        const int second = this->active.back();
        this->active.pop_back();
        const auto split = this->splitCorners.find(number);
        if(split != this->splitCorners.end())
        {
            this->active.push_back(split->second);
        }
        if(this->active.empty())
        {
            ThrowDamaged();
        }
        const int first = this->active.back();
        const std::array<int, 3> face{ getVertex(Previous(first)), getVertex(Next(first)), getVertex(Previous(second)) };
        const int merged = getVertex(Next(second));
        Connect(first, corner + 2);
        Connect(second, corner + 1);
        this->active.back() = corner;
        symbols.Merge(merged, face[0]);
        symbols.Count(face, { 0, 1, 1 });
        setFace(face);
        const int start = Next(second);
        int step = start;
        do
        {
            SetVertex(step, face[0]);
            step = SwingLeft(this->tables.front(), step);
        } while(step != NONE && step != start);
        if(merged != face[0])
        {
            this->tables.front().leftCorners[static_cast<size_t>(merged)] = NONE;
        }
        canSplit = false;
        break;
    }
    case NSymbol::RIGHT:
    {
        const int first = this->active.back();
        const std::array<int, 3> face{ getVertex(Previous(first)), getVertex(Next(first)), AddVertex() };
        Connect(first, corner + 2);
        this->active.back() = corner;
        symbols.Count(face, { 1, 1, 2 });
        setFace(face);
        break;
    }
    case NSymbol::LEFT:
    {
        const int first = this->active.back();
        const std::array<int, 3> face{ getVertex(Next(first)), AddVertex(), getVertex(Previous(first)) };
        Connect(first, corner + 1);
        this->active.back() = corner;
        symbols.Count(face, { 1, 2, 1 });
        setFace(face);
        break;
    }
    case NSymbol::END:
    {
        const int first = AddVertex();
        const int second = AddVertex();
        const std::array<int, 3> face{ first, second, AddVertex() };
        this->active.push_back(corner);
        symbols.Count(face, { 2, 2, 2 });
        setFace(face);
        break;
    }
    }

    const quint32 encoderNumber = symbolCount - number - 1;
    while(canSplit && !this->splits.empty() && this->splits.back().source == encoderNumber)
    {
        const NSplit split = this->splits.back();
        this->splits.pop_back();
        if(split.target >= symbolCount)
        {
            ThrowDamaged();
        }
        const int top = this->active.back();
        this->splitCorners.insert_or_assign(symbolCount - split.target - 1, split.isRight ? Next(top) : Previous(top));
    }
}

void NDracoTopology::AddStartFace(int corner)
{
    // The triangle that the encoder began with closes a hole with three edges.
    int second = Previous(corner);
    while(GetOpposite(second) != NONE)
    {
        second = Previous(GetOpposite(second));
        if(second == Previous(corner))
        {
            ThrowDamaged();
        }
    }
    int third = Next(corner);
    while(GetOpposite(third) != NONE)
    {
        third = Next(GetOpposite(third));
        if(third == Next(corner))
        {
            ThrowDamaged();
        }
    }
    const int added = static_cast<int>(this->opposites.size());
    this->opposites.insert(this->opposites.end(), 3, NONE);
    std::vector<int>& vertices = this->tables.front().vertices;
    vertices.insert(vertices.end(), 3, NONE);
    const std::array<int, 3> face{ vertices[static_cast<size_t>(Next(second))], vertices[static_cast<size_t>(Next(third))], vertices[static_cast<size_t>(Next(corner))] };
    Connect(added, corner);
    Connect(added + 1, second);
    Connect(added + 2, third);
    for(int index = 0; index < 3; index++)
    {
        SetVertex(added + index, face[static_cast<size_t>(index)]);
    }
}

void NDracoTopology::ReadSeams(std::span<NDracoFlags> flags)
{
    const size_t cornerCount = GetCornerCount();
    this->tables.resize(1 + flags.size());
    for(size_t index = 0; index < flags.size(); index++)
    {
        this->tables[index + 1].seams.assign(cornerCount, false);
        this->tables[index + 1].seamVertices.assign(this->tables.front().leftCorners.size(), false);
    }
    const std::vector<int>& vertices = this->tables.front().vertices;
    const auto mark = [&vertices](NTable& table, int corner)
    {
        table.seams[static_cast<size_t>(corner)] = true;
        table.seamVertices[static_cast<size_t>(vertices[static_cast<size_t>(Next(corner))])] = true;
        table.seamVertices[static_cast<size_t>(vertices[static_cast<size_t>(Previous(corner))])] = true;
    };
    for(int corner = 0; static_cast<size_t>(corner) < cornerCount; corner++)
    {
        const int opposite = GetOpposite(corner);
        for(size_t index = 0; index < flags.size(); index++)
        {
            if(opposite == NONE)
            {
                mark(this->tables[index + 1], corner);
            }
            else if(opposite >= corner && flags[index].Read())
            {
                mark(this->tables[index + 1], corner);
                mark(this->tables[index + 1], opposite);
            }
        }
    }
    for(size_t index = 0; index < flags.size(); index++)
    {
        NumberVertices(this->tables[index + 1]);
    }
}

void NDracoTopology::NumberVertices(NTable& table) const
{
    const NTable& shape = this->tables.front();
    table.vertices.assign(GetCornerCount(), NONE);
    for(size_t vertex = 0; vertex < shape.leftCorners.size(); vertex++)
    {
        const int start = shape.leftCorners[vertex];
        if(start == NONE)
        {
            continue;
        }
        int first = start;
        if(table.seamVertices[vertex])
        {
            for(int step = SwingLeft(table, start); step != NONE && step != start; step = SwingLeft(table, step))
            {
                first = step;
            }
        }
        int number = static_cast<int>(table.leftCorners.size());
        table.leftCorners.push_back(first);
        table.vertices[static_cast<size_t>(first)] = number;
        for(int step = SwingRight(shape, first); step != NONE && step != first; step = SwingRight(shape, step))
        {
            if(table.seams[static_cast<size_t>(Next(step))])
            {
                number = static_cast<int>(table.leftCorners.size());
                table.leftCorners.push_back(step);
            }
            table.vertices[static_cast<size_t>(step)] = number;
        }
    }
    if(std::ranges::find(table.vertices, NONE) != table.vertices.end())
    {
        ThrowDamaged();
    }
}

int NDracoTopology::AddVertex()
{
    if(this->vertexCount >= this->maxVertices)
    {
        ThrowDamaged();
    }
    this->tables.front().leftCorners.push_back(NONE);
    return this->vertexCount++;
}

void NDracoTopology::Connect(int first, int second)
{
    // Every edge has two sides, so walking around a vertex always comes to an end.
    int& firstOpposite = this->opposites[static_cast<size_t>(first)];
    int& secondOpposite = this->opposites[static_cast<size_t>(second)];
    if(first == second || firstOpposite != NONE || secondOpposite != NONE)
    {
        ThrowDamaged();
    }
    firstOpposite = second;
    secondOpposite = first;
}

void NDracoTopology::SetVertex(int corner, int vertex)
{
    NTable& shape = this->tables.front();
    shape.vertices[static_cast<size_t>(corner)] = vertex;
    shape.leftCorners[static_cast<size_t>(vertex)] = corner;
}

int NDracoTopology::GetOpposite(int corner) const
{
    return this->opposites[static_cast<size_t>(corner)];
}

}
