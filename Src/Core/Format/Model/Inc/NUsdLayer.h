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

// Something from another place that belongs to a thing
struct NUsdLink
{
    QByteArray file; // empty for the same file
    QByteArray path; // empty for the main thing of the file
};

// One thing in the scene, such as a mesh or a material
struct NUsdPrim
{
    QByteArray path;
    QByteArray name;
    QByteArray type;
    std::optional<size_t> parent; // its number in the layer
    bool isPattern = false;       // only counts where others link to it
    std::vector<NUsdLink> links;
    QHash<QByteArray, NUsdProperty> properties;

    // An empty value if there is none
    [[nodiscard]] NUsdValue Read(const QByteArray& property) const;
    [[nodiscard]] QByteArray ReadText(const QByteArray& property) const;
    [[nodiscard]] double ReadNumber(const QByteArray& property, double missing) const;
};

// What a file says
struct NUsdContent
{
    std::vector<NUsdPrim> prims;   // parents come before their children
    QByteArray mainPrim;           // the name of the one that others get, may be empty
    std::vector<QByteArray> files; // more files that describe the same scene
};

// A file of Universal Scene Description. Other files that it names are not read.
class NUsdLayer final
{
public:
    static constexpr size_t HEAD_SIZE = 8; // for IsMatch

    explicit NUsdLayer(const NFileReaderPtr& file);

    [[nodiscard]] static bool IsMatch(const QByteArray& head);

    [[nodiscard]] const std::vector<NUsdPrim>& GetPrims() const; // parents come before their children
    [[nodiscard]] const std::vector<QByteArray>& GetFiles() const;
    // The path of the thing that others get, or an empty path
    [[nodiscard]] QByteArray GetMainPath() const;
    // nullptr if there is none
    [[nodiscard]] const NUsdPrim* Find(const QByteArray& path) const;

private:
    NUsdContent content;
    QHash<QByteArray, size_t> numbers;
};

}
