#include "NLightwaveWriter.h"

#include "NByteBuilder.h"
#include "NDefine.h"
#include "NModelInput.h"
#include "NModelNames.h"
#include "NPackField.h"

namespace NoAdZip
{

namespace
{

const QByteArray COORD_NAME = QByteArrayLiteral("UVMap");

void AddFloats(NByteBuilder& data, std::span<const float> numbers)
{
    for(const float number : numbers)
    {
        data.AddBe(std::bit_cast<quint32>(number));
    }
}

// With a zero byte, and with an even size
void AddText(NByteBuilder& data, const QByteArray& text)
{
    data.AddBytes(text);
    data.AddU8(0);
    data.Pad(sizeof(quint16));
}

// Small numbers have two bytes, and larger ones four.
void AddIndex(NByteBuilder& data, quint32 index)
{
    constexpr quint32 FIRST_LARGE = 0xFF00;
    constexpr quint32 LARGE = 0xFF000000;
    if(index < FIRST_LARGE)
    {
        data.AddBe(static_cast<quint16>(index));
    }
    else
    {
        data.AddBe(LARGE | index);
    }
}

// The chunks in others have a smaller size field. All of them are filled up to an even size.
template <typename TSize>
void AddChunk(NByteBuilder& out, const char* id, const NByteBuilder& data)
{
    out.AddBytes(QByteArray(id));
    out.AddBe(NPackField::Fit<TSize>(data.GetBytes().size()));
    out.AddBytes(data.GetBytes());
    out.Pad(sizeof(quint16));
}

void AddPart(NByteBuilder& out, const char* id, const std::function<void(NByteBuilder& data)>& fill)
{
    NByteBuilder data;
    fill(data);
    AddChunk<quint16>(out, id, data);
}

void AddTexture(NByteBuilder& surface, quint32 image)
{
    constexpr quint16 BY_COORDS = 5;
    constexpr quint16 REPEAT = 1;
    AddPart(surface, "BLOK", [image](NByteBuilder& block)
            {
                AddPart(block, "IMAP", [](NByteBuilder& map)
                        {
                            AddText(map, QByteArrayLiteral("\x80")); // the order
                            AddPart(map, "CHAN", [](NByteBuilder& data)
                                    {
                                        data.AddBytes(QByteArrayLiteral("COLR"));
                                    });
                            AddPart(map, "ENAB", [](NByteBuilder& data)
                                    {
                                        data.AddBe(quint16{ 1 });
                                    });
                        });
                AddPart(block, "PROJ", [](NByteBuilder& data)
                        {
                            data.AddBe(BY_COORDS);
                        });
                AddPart(block, "IMAG", [image](NByteBuilder& data)
                        {
                            AddIndex(data, image);
                        });
                AddPart(block, "WRAP", [](NByteBuilder& data)
                        {
                            data.AddBe(REPEAT);
                            data.AddBe(REPEAT);
                        });
                AddPart(block, "VMAP", [](NByteBuilder& data)
                        {
                            AddText(data, COORD_NAME);
                        });
            });
}

[[nodiscard]] NByteBuilder MakeSurface(const NModelInput::NMaterial& material, const QByteArray& name)
{
    constexpr quint16 BOTH_SIDES = 3;
    constexpr float ROUND = std::numbers::pi_v<float> / 2; // edges below this angle are smooth
    constexpr quint16 NO_ENVELOPE = 0;
    NByteBuilder surface;
    AddText(surface, name);
    AddText(surface, {}); // the surface that this one is based on
    AddPart(surface, "COLR", [&material](NByteBuilder& data)
            {
                AddFloats(data, std::array{ static_cast<float>(material.color[0]), static_cast<float>(material.color[1]), static_cast<float>(material.color[2]) });
                data.AddBe(NO_ENVELOPE);
            });
    AddPart(surface, "DIFF", [](NByteBuilder& data)
            {
                AddFloats(data, std::array{ 1.0F });
                data.AddBe(NO_ENVELOPE);
            });
    AddPart(surface, "TRAN", [&material](NByteBuilder& data)
            {
                AddFloats(data, std::array{ static_cast<float>(1 - material.alpha) });
                data.AddBe(NO_ENVELOPE);
            });
    AddPart(surface, "SMAN", [](NByteBuilder& data)
            {
                AddFloats(data, std::array{ ROUND });
            });
    AddPart(surface, "SIDE", [](NByteBuilder& data)
            {
                data.AddBe(BOTH_SIDES);
            });
    if(material.image != NModelInput::NONE)
    {
        AddTexture(surface, static_cast<quint32>(material.image) + 1);
    }
    return surface;
}

// What only Modo stores about a layer
void AddModoFields(NByteBuilder& layer, quint32 number)
{
    constexpr quint16 NO_PARENT = 0xFFFF;
    constexpr float DETAIL = 2; // of round surfaces
    constexpr float CURVE_ANGLE = 0.0872665F;
    constexpr quint32 RENDER_DETAIL = 0x100000;
    layer.AddBe(NO_PARENT);
    AddFloats(layer, std::array{ DETAIL, CURVE_ANGLE });
    AddFloats(layer, std::array{ 1.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F }); // no turn
    layer.AddBe(RENDER_DETAIL);
    layer.AddBe(number);
}

void AddLayer(NByteBuilder& out, const NModelInput& model, const NModelInput::NMesh& mesh, quint16 number, bool isModo)
{
    constexpr std::array<float, 3> CENTER{};
    constexpr quint16 CORNERS = 3;
    NByteBuilder layer;
    layer.AddBe(number);
    layer.AddBe(quint16{ 0 }); // visible
    AddFloats(layer, CENTER);
    AddText(layer, mesh.name.toUtf8());
    if(isModo)
    {
        AddModoFields(layer, number);
    }
    NByteBuilder points;
    NByteBuilder coords;
    NByteBuilder faces;
    NByteBuilder tags;
    coords.AddBytes(QByteArrayLiteral("TXUV"));
    coords.AddBe(quint16{ 2 });
    AddText(coords, COORD_NAME);
    faces.AddBytes(QByteArrayLiteral("FACE"));
    tags.AddBytes(isModo ? QByteArrayLiteral("MATR") : QByteArrayLiteral("SURF"));
    bool hasCoords = false;
    quint32 start = 0;
    quint32 face = 0;
    for(const NModelInput::NPart& part : NModelInput::MakeParts(mesh.shape))
    {
        hasCoords = hasCoords || !part.coords.empty();
        for(size_t point = 0; point < part.points.size(); point++)
        {
            AddFloats(points, part.points[point]);
            if(!part.coords.empty())
            {
                AddIndex(coords, start + static_cast<quint32>(point));
                AddFloats(coords, part.coords[point]);
            }
        }
        for(size_t corner = 0; corner < part.triangles.size(); corner++)
        {
            if(corner % CORNERS == 0)
            {
                faces.AddBe(CORNERS);
                AddIndex(tags, face);
                tags.AddBe(static_cast<quint16>(model.GetMaterialNumber(part.material)));
                face++;
            }
            AddIndex(faces, start + part.triangles[corner]);
        }
        start += static_cast<quint32>(part.points.size());
    }
    AddChunk<quint32>(out, "LAYR", layer);
    AddChunk<quint32>(out, "PNTS", points);
    if(hasCoords)
    {
        AddChunk<quint32>(out, "VMAP", coords);
    }
    AddChunk<quint32>(out, "POLS", faces);
    AddChunk<quint32>(out, "PTAG", tags);
}

// The things in a scene of Modo. Materials belong to a mask, which is for the faces with one tag.
class NModoScene final
{
public:
    explicit NModoScene(NByteBuilder& out)
        : out(out)
    {
        // Single numbers have the place of their name in this list.
        NByteBuilder names;
        names.AddBe(quint32{ 2 });
        AddText(names, QByteArrayLiteral("unknown"));
        AddText(names, QByteArrayLiteral("tranAmt"));
        AddChunk<quint32>(this->out, "CHNM", names);
        this->renderer = AddItem("polyRender", {}, {});
    }

    void AddMesh(const QString& name, quint32 layer)
    {
        constexpr quint32 FLAGS = 1;
        constexpr quint32 WIRE_COLOR = 0xC8C8C8FF;
        static_cast<void>(AddItem("mesh", name.toUtf8(), [layer](NByteBuilder& item)
                                  {
                                      AddPart(item, "LAYR", [layer](NByteBuilder& data)
                                              {
                                                  data.AddBe(layer);
                                                  data.AddBe(FLAGS);
                                                  data.AddBe(WIRE_COLOR);
                                              });
                                  }));
    }

    // picture: empty if there is none
    void AddMaterial(const NModelInput::NMaterial& material, const QByteArray& tag, const QString& picture)
    {
        const quint32 mask = AddItem("mask", tag, [this, &tag](NByteBuilder& item)
                                     {
                                         AddLink(item, "parent", this->renderer);
                                         AddTextValue(item, "ptyp", "Material");
                                         AddTextValue(item, "ptag", tag);
                                     });
        static_cast<void>(AddItem("advancedMaterial", material.name.toUtf8(), [&material, mask](NByteBuilder& item)
                                  {
                                      AddLink(item, "parent", mask);
                                      AddPart(item, "CHAN", [&material](NByteBuilder& data)
                                              {
                                                  constexpr quint16 TRANSPARENCY = 1;
                                                  data.AddBe(TRANSPARENCY);
                                                  data.AddBe(IS_FLOAT);
                                                  AddFloats(data, std::array{ static_cast<float>(1 - material.alpha) });
                                              });
                                      AddPart(item, "CHNV", [&material](NByteBuilder& data)
                                              {
                                                  constexpr std::array NAMES{ "R", "G", "B" };
                                                  AddText(data, QByteArrayLiteral("diffCol"));
                                                  data.AddBe(IS_FLOAT);
                                                  data.AddBe(static_cast<quint16>(NAMES.size()));
                                                  for(size_t part = 0; part < NAMES.size(); part++)
                                                  {
                                                      AddText(data, NAMES[part]);
                                                      AddFloats(data, std::array{ static_cast<float>(material.color[part]) });
                                                  }
                                              });
                                  }));
        if(!picture.isEmpty())
        {
            AddPicture(picture, mask);
        }
    }

private:
    using NFill = std::function<void(NByteBuilder& item)>;

    static constexpr quint16 IS_FLOAT = 2;

    void AddPicture(const QString& picture, quint32 mask)
    {
        const quint32 file = AddItem("videoStill", {}, [&picture](NByteBuilder& item)
                                     {
                                         AddTextValue(item, "filename", picture.toUtf8());
                                     });
        const quint32 place = AddItem("txtrLocator", {}, [](NByteBuilder& item)
                                      {
                                          AddTextValue(item, "projType", "uv");
                                          AddTextValue(item, "uvMap", COORD_NAME);
                                      });
        static_cast<void>(AddItem("imageMap", {}, [mask, file, place](NByteBuilder& item)
                                  {
                                      AddLink(item, "parent", mask, 1);
                                      AddLink(item, "shadeLoc", place);
                                      AddLink(item, "shadeLoc", file, 1);
                                      AddTextValue(item, "effect", "diffColor");
                                  }));
    }

    // Returns the number of the item.
    quint32 AddItem(const QByteArray& kind, const QByteArray& name, const NFill& fill)
    {
        const quint32 number = this->count++;
        NByteBuilder item;
        AddText(item, kind);
        AddText(item, name);
        item.AddBe(number);
        if(fill)
        {
            fill(item);
        }
        AddPart(item, "UNIQ", [&kind, number](NByteBuilder& data)
                {
                    constexpr int DIGITS = 3;
                    AddText(data, kind + QByteArray::number(number + 1).rightJustified(DIGITS, '0'));
                });
        AddChunk<quint32>(this->out, "ITEM", item);
        return number;
    }

    static void AddLink(NByteBuilder& item, const QByteArray& graph, quint32 target, quint32 order = 0)
    {
        AddPart(item, "LINK", [&graph, target, order](NByteBuilder& data)
                {
                    AddText(data, graph);
                    data.AddBe(target);
                    data.AddBe(order);
                });
    }

    static void AddTextValue(NByteBuilder& item, const QByteArray& name, const QByteArray& value)
    {
        AddPart(item, "CHNS", [&name, &value](NByteBuilder& data)
                {
                    AddText(data, name);
                    AddText(data, value);
                });
    }

    NByteBuilder& out;
    quint32 count = 0;
    quint32 renderer = 0; // the item that all materials are below
};

void AddSurfaces(NByteBuilder& data, const std::vector<NModelInput::NMaterial>& materials, const std::vector<QByteArray>& names, const QStringList& images)
{
    for(qsizetype image = 0; image < images.size(); image++)
    {
        NByteBuilder clip;
        clip.AddBe(static_cast<quint32>(image + 1));
        AddPart(clip, "STIL", [&images, image](NByteBuilder& path)
                {
                    AddText(path, images[image].toUtf8());
                });
        AddChunk<quint32>(data, "CLIP", clip);
    }
    for(size_t material = 0; material < materials.size(); material++)
    {
        AddChunk<quint32>(data, "SURF", MakeSurface(materials[material], names[material]));
    }
}

void AddVersion(NByteBuilder& out)
{
    constexpr quint32 MAJOR = 2;
    constexpr quint32 MINOR = 1;
    NByteBuilder version;
    version.AddBe(MAJOR);
    version.AddBe(MINOR);
    AddText(version, QByteArray(APP_NAME.data(), APP_NAME.size()));
    AddChunk<quint32>(out, "VRSN", version);
}

}

QStringList NLightwaveWriter::GetSuffixes() const
{
    return { QStringLiteral("lwo"), QStringLiteral("lxo") };
}

void NLightwaveWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    const bool isModo = job.suffix == QLatin1StringView("lxo");
    const NModelInput model(job, input, !isModo);
    const std::vector<NModelInput::NMaterial> materials = model.GetAllMaterials();
    static_cast<void>(NPackField::Fit<quint16>(materials.size()));
    const QStringList images = model.WriteImages(out);
    NModelNames unique(false);
    std::vector<QByteArray> names;
    NByteBuilder tags;
    for(const NModelInput::NMaterial& material : materials)
    {
        names.push_back(unique.Add(material.name));
        AddText(tags, names.back());
    }
    NByteBuilder data;
    data.AddBytes(isModo ? QByteArrayLiteral("LXOB") : QByteArrayLiteral("LWO2"));
    if(isModo)
    {
        AddVersion(data);
    }
    AddChunk<quint32>(data, "TAGS", tags);
    quint16 number = 0;
    for(const NModelInput::NMesh& mesh : model.GetMeshes())
    {
        AddLayer(data, model, mesh, number, isModo);
        number = NPackField::Fit<quint16>(quint64{ number } + 1);
    }
    if(isModo)
    {
        NModoScene scene(data);
        for(size_t mesh = 0; mesh < model.GetMeshes().size(); mesh++)
        {
            scene.AddMesh(model.GetMeshes()[mesh].name, static_cast<quint32>(mesh));
        }
        for(size_t material = 0; material < materials.size(); material++)
        {
            scene.AddMaterial(materials[material], names[material], NModelInput::GetImageName(materials[material], images));
        }
    }
    else
    {
        AddSurfaces(data, materials, names, images);
    }
    NByteBuilder file;
    AddChunk<quint32>(file, "FORM", data);
    out.Write(file.GetBytes());
}

}
