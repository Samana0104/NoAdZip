#pragma once

#include "NModelInput.h"

namespace NoAdZip
{

// A property of a thing in a scene of Universal Scene Description
struct NUsdAttribute
{
    static constexpr QByteArrayView RELATION{ "rel" };

    // Nothing, a switch, fractions, whole numbers, or a text
    using NValue = std::variant<std::monostate, bool, std::vector<float>, std::vector<quint32>, QByteArray>;

    QByteArray type; // of the value. RELATION if the property only points to something
    QByteArray name;
    NValue value{};
    QByteArray target{};        // the path of what it points to
    QByteArray interpolation{}; // how a list of values belongs to the points
    bool isUniform = false;     // never changes with time

    [[nodiscard]] bool IsArray() const
    {
        return this->type.endsWith("[]");
    }
    [[nodiscard]] bool IsRelation() const
    {
        return this->type == RELATION;
    }
};

struct NUsdNode
{
    QByteArray name;
    QByteArray type;
    QString displayName{};
    bool hasMaterial = false;
    std::vector<NUsdAttribute> attributes{};
    std::vector<NUsdNode> children{};
};

// A 3D model as a scene, before it becomes text or binary
class NUsdScene final
{
public:
    static constexpr QByteArrayView ROOT_NAME{ "Root" };
    static constexpr QByteArrayView MATERIAL_SCHEMA{ "MaterialBindingAPI" };
    static constexpr QByteArrayView UP_AXIS{ "Y" };

    NUsdScene() = delete;

    // images: where the pictures are, in the same order as in the model
    [[nodiscard]] static NUsdNode Make(const NModelInput& model, const QStringList& images);
    [[nodiscard]] static QByteArray ToText(const NUsdNode& scene);
    // The numbers in one item of a type such as float3 or normal3f[]
    [[nodiscard]] static size_t GetWidth(const QByteArray& type);

private:
    [[nodiscard]] static NUsdNode MakeMaterial(const NModelInput::NMaterial& material, const QByteArray& name, const QStringList& images);
    [[nodiscard]] static NUsdNode MakePart(const NModelInput::NPart& part, const QByteArray& name, const QByteArray& material);
    static void AddText(QByteArray& text, const NUsdNode& node, int depth);
    static void AddText(QByteArray& text, const NUsdAttribute& attribute, const QByteArray& indent);
    static void AddValue(QByteArray& text, const NUsdAttribute& attribute);
};

}
