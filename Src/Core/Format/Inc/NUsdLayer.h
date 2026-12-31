#pragma once

#include "NFileReader.h"

namespace NoAdZip
{

// A value of a property. Vectors and matrices are given as their numbers, one after another, and quaternions start with the real part.
struct NUsdValue
{
    std::vector<double> numbers;
    std::vector<QByteArray> texts; // names, texts, and paths of files
};

struct NUsdProperty
{
    QByteArray type;                 // such as "point3f[]"
    std::function<NUsdValue()> read; // empty if there is no value. May throw NArchiveError. Safe to use from several threads.
    QByteArray interpolation;        // which corners share a value
    std::vector<QByteArray> targets; // paths of other things that this one points to
};

// One thing in the scene, such as a mesh or a material
struct NUsdPrim
{
    QByteArray path;
    QByteArray name;
    QByteArray type;
    std::optional<size_t> parent; // its number in the layer
    QHash<QByteArray, NUsdProperty> properties;

    // An empty value if there is none
    [[nodiscard]] NUsdValue Read(const QByteArray& property) const;
    [[nodiscard]] QByteArray ReadText(const QByteArray& property) const;
    [[nodiscard]] double ReadNumber(const QByteArray& property, double missing) const;
};

// What a file of Universal Scene Description says. Other files that it names are not read.
class NUsdLayer final
{
public:
    static constexpr size_t HEAD_SIZE = 8; // for IsMatch

    explicit NUsdLayer(const NFileReaderPtr& file);

    [[nodiscard]] static bool IsMatch(const QByteArray& head);

    [[nodiscard]] const std::vector<NUsdPrim>& GetPrims() const; // parents come before their children
    // nullptr if there is none
    [[nodiscard]] const NUsdPrim* Find(const QByteArray& path) const;

private:
    std::vector<NUsdPrim> prims;
    QHash<QByteArray, size_t> numbers;
};

}
