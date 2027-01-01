#include "NBlendWriter.h"

#include <QSet>

#include "NBlendBuilder.h"
#include "NModelInput.h"

namespace NoAdZip
{

namespace
{

using NRecord = NBlendBuilder::NRecord;

constexpr int VERSION = 280;

// The structures of Blender 2.80, with only the fields that need a value. Blender sets the others to zero.
constexpr QByteArrayView STRUCTURES = R"(
Link{Link *next;Link *prev;}
ListBase{void *first;void *last;}
FileGlobal{char subvstr[4];short subversion;short minversion;short minsubversion;char pad[6];bScreen *curscreen;Scene *curscene;ViewLayer *cur_view_layer;}
ID{void *next;void *prev;ID *newid;Library *lib;char name[66];short flag;int tag;int us;int icon_id;int recalc;char pad[4];IDProperty *properties;}
CustomDataLayer{int type;int offset;int flag;int active;int active_rnd;int active_clone;int active_mask;int uid;char name[64];void *data;}
CustomData{CustomDataLayer *layers;int typemap[42];int totlayer;int maxlayer;int totsize;char pad[4];BLI_mempool *pool;CustomDataExternal *external;}
MVert{float co[3];short no[3];char flag;char bweight;}
MEdge{int v1;int v2;char crease;char bweight;short flag;}
MPoly{int loopstart;int totloop;short mat_nr;char flag;char pad;}
MLoop{int v;int e;}
MLoopUV{float uv[2];int flag;}
MLoopCol{uchar r;uchar g;uchar b;uchar a;}
Mesh{ID id;Material **mat;MPoly *mpoly;MLoop *mloop;MVert *mvert;MEdge *medge;CustomData vdata;CustomData edata;CustomData fdata;CustomData pdata;CustomData ldata;int totvert;int totedge;int totpoly;int totloop;int totface;int act_face;float loc[3];float size[3];short texflag;short flag;float smoothresh;short totcol;char subdiv;char subdivr;char pad[4];}
Object{ID id;short type;short partype;char pad[4];Object *parent;void *data;Material **mat;char *matbits;int totcol;int actcol;float loc[3];float size[3];float dscale[3];float rot[3];float quat[4];float dquat[4];float rotAxis[3];float drotAxis[3];float parentinv[4][4];short rotmode;char dt;char empty_drawtype;float empty_drawsize;float col[4];float dupfacesca;}
bNodeSocketValueFloat{int subtype;float value;float min;float max;}
bNodeSocketValueVector{int subtype;float value[3];float min;float max;}
bNodeSocketValueRGBA{float value[4];}
bNodeSocket{bNodeSocket *next;bNodeSocket *prev;char identifier[64];char name[64];short type;short flag;short limit;short in_out;char idname[64];void *default_value;}
bNode{bNode *next;bNode *prev;char name[64];int flag;short type;char pad[2];char idname[64];ListBase inputs;ListBase outputs;ID *id;void *storage;float locx;float locy;float width;float height;float color[3];char pad2[4];}
bNodeLink{bNodeLink *next;bNodeLink *prev;bNode *fromnode;bNode *tonode;bNodeSocket *fromsock;bNodeSocket *tosock;int flag;int pad;}
bNodeTree{ID id;char idname[64];ListBase nodes;ListBase links;int type;int init;int flag;int chunksize;}
TexMapping{float loc[3];float rot[3];float size[3];int flag;char projx;char projy;char projz;char mapping;int type;}
ColorMapping{float bright;float contrast;float saturation;int flag;float blend_color[3];float blend_factor;int blend_type;char pad[4];}
NodeTexBase{TexMapping tex_mapping;ColorMapping color_mapping;}
ImageUser{int framenr;int frames;int offset;int sfra;}
NodeTexImage{NodeTexBase base;ImageUser iuser;int color_space;int projection;float projection_blend;int interpolation;int extension;int pad;}
Material{ID id;short flag;char pad[2];float r;float g;float b;float a;float specr;float specg;float specb;float spec;float roughness;float metallic;char use_nodes;char pr_type;short pr_flag;char blend_method;char blend_shadow;char blend_flag;char pad2[1];float alpha_threshold;bNodeTree *nodetree;}
ColorManagedColorspaceSettings{char name[64];}
PackedFile{int size;int seek;void *data;}
ImagePackedFile{ImagePackedFile *next;ImagePackedFile *prev;PackedFile *packedfile;char filepath[1024];}
Image{ID id;char name[1024];short source;short type;int flag;PackedFile *packedfile;ListBase packedfiles;int gen_x;int gen_y;float gen_color[4];float aspx;float aspy;ColorManagedColorspaceSettings colorspace_settings;char alpha_mode;char pad[7];}
CollectionObject{CollectionObject *next;CollectionObject *prev;Object *ob;}
CollectionChild{CollectionChild *next;CollectionChild *prev;Collection *collection;}
Collection{ID id;ListBase gobject;ListBase children;}
LayerCollection{LayerCollection *next;LayerCollection *prev;Collection *collection;short flag;short runtime_flag;char pad[4];ListBase layer_collections;}
ViewLayer{ViewLayer *next;ViewLayer *prev;char name[64];short flag;char pad[6];ListBase object_bases;Base *basact;ListBase layer_collections;LayerCollection *active_collection;int layflag;int passflag;float pass_alpha_threshold;int samples;}
ColorManagedViewSettings{int flag;char pad[4];char look[64];char view_transform[64];float exposure;float gamma;}
ColorManagedDisplaySettings{char display_device[64];}
ImageFormatData{char imtype;char depth;char planes;char flag;char quality;char compress;char pad[2];ColorManagedViewSettings view_settings;ColorManagedDisplaySettings display_settings;}
rctf{float xmin;float xmax;float ymin;float ymax;}
CurveMapPoint{float x;float y;short flag;short shorty;}
CurveMap{short totpoint;short flag;float range;float mintable;float maxtable;float ext_in[2];float ext_out[2];CurveMapPoint *curve;CurveMapPoint *table;}
CurveMapping{int flag;int cur;int preset;int changed_timestamp;rctf curr;rctf clipr;CurveMap cm[4];float black[3];float white[3];float bwmul[3];float sample[3];}
RenderData{ImageFormatData im_format;int mode;int scemode;rctf border;CurveMapping mblur_shutter_curve;short bake_filter;short bake_samples;int cfra;int sfra;int efra;int images;int framapto;float framelen;int frame_step;short size;short frs_sec;int xsch;int ysch;int tilex;int tiley;float xasp;float yasp;float frs_sec_base;float gauss;int color_mgt_flag;float dither_intensity;short simplify_subsurf;short simplify_subsurf_render;float simplify_particles;float simplify_particles_render;float unit_line_thickness;char pic[1024];char engine[32];short preview_pixel_size;char pad[6];}
UnitSettings{float scale_length;char system;char system_rotation;short flag;char length_unit;char mass_unit;char time_unit;char pad[5];}
PhysicsSettings{float gravity[3];int flag;}
AudioData{int mixrate;float main;float speed_of_sound;float doppler_factor;int distance_model;short flag;char pad[2];float volume;char pad2[4];}
DisplaySafeAreas{float title[2];float action[2];float title_center[2];float action_center[2];}
ToolSettings{char object_flag;char transform_pivot_point;short annotate_thickness;float doublimit;float vgroup_weight;char selectmode;char proportional;char pad;float proportional_size;float select_thresh;}
SceneEEVEE{int flag;int gi_diffuse_bounces;int gi_cubemap_resolution;int gi_visibility_resolution;float gi_irradiance_smoothing;float gi_glossy_clamp;float gi_filter_quality;float gi_cubemap_draw_size;float gi_irradiance_draw_size;int taa_samples;int taa_render_samples;int sss_samples;float sss_jitter_threshold;float ssr_quality;float ssr_max_roughness;float ssr_thickness;float ssr_border_fade;float ssr_firefly_fac;float volumetric_start;float volumetric_end;int volumetric_tile_size;int volumetric_samples;float volumetric_sample_distribution;float volumetric_light_clamp;int volumetric_shadow_samples;float gtao_distance;float gtao_factor;float gtao_quality;float bokeh_max_size;float bokeh_threshold;float bloom_color[3];float bloom_threshold;float bloom_knee;float bloom_intensity;float bloom_radius;float bloom_clamp;int motion_blur_samples;float motion_blur_shutter;int shadow_method;int shadow_cube_size;int shadow_cascade_size;float overscan;float light_threshold;int pad;}
Scene{ID id;ToolSettings *toolsettings;ListBase view_layers;Collection *master_collection;DisplaySafeAreas safe_areas;RenderData r;AudioData audio;UnitSettings unit;PhysicsSettings physics_settings;ColorManagedViewSettings view_settings;ColorManagedDisplaySettings display_settings;ColorManagedColorspaceSettings sequencer_colorspace_settings;SceneEEVEE eevee;}
)";

class NBlendScene final
{
public:
    explicit NBlendScene(const NModelInput& model)
        : model(model)
        , builder(VERSION, STRUCTURES)
    {
    }

    [[nodiscard]] QByteArray Make()
    {
        this->scenePlace = this->builder.GetPlace();
        NRecord start = this->builder.Make("FileGlobal");
        constexpr int SUBVERSION = 75;
        start.SetText("subvstr", " 75");
        start.Set("subversion", SUBVERSION);
        start.Set("minversion", VERSION);
        start.SetPointer("curscene", this->scenePlace);
        this->builder.Add("GLOB", this->builder.GetPlace(), start);

        for(const NModelInput::NImage& image : this->model.GetImages())
        {
            AddImage(image);
        }
        for(const NModelInput::NMaterial& material : this->model.GetAllMaterials())
        {
            AddMaterial(material);
        }
        for(const NModelInput::NMesh& mesh : this->model.GetMeshes())
        {
            if(!mesh.shape.points.empty())
            {
                AddMesh(mesh);
            }
        }
        AddCollection();
        AddScene();
        const QByteArray file = this->builder.Finish();
        return file;
    }

private:
    struct NSocket
    {
        const char* name;
        int kind;
        std::array<double, 4> value{};
        double most = 1;
    };
    struct NNode
    {
        quint64 place = 0;
        std::vector<quint64> inputs;
        std::vector<quint64> outputs;
    };
    // The kinds of sockets
    static constexpr int NUMBER = 0;
    static constexpr int VECTOR = 1;
    static constexpr int COLOR = 2;
    static constexpr int SHADER = 3;

    // Names start with the code of the kind, and no two things of a kind have the same one.
    [[nodiscard]] NRecord MakeNamed(const QByteArray& type, const QByteArray& code, const QString& name, int users = 1)
    {
        constexpr qsizetype MAX_NAME_SIZE = 63;
        constexpr qsizetype ROOM_FOR_NUMBER = 8;
        const QByteArray wanted = name.isEmpty() ? type : name.toUtf8();
        QByteArray unique = code + wanted;
        for(int number = 1; this->names.contains(unique) || unique.size() > MAX_NAME_SIZE; number++)
        {
            QString shorter = name;
            while(shorter.toUtf8().size() > MAX_NAME_SIZE - ROOM_FOR_NUMBER)
            {
                shorter.chop(1);
            }
            unique = code + (shorter.isEmpty() ? type : shorter.toUtf8()) + '.' + QByteArray::number(number).rightJustified(3, '0');
        }
        this->names.insert(unique);
        NRecord record = this->builder.Make(type);
        record.SetText("id.name", unique);
        record.Set("id.us", users);
        return record;
    }

    // A list whose items know their neighbors
    void AddList(const std::vector<quint64>& places, std::vector<NRecord>& records)
    {
        for(size_t index = 0; index < records.size(); index++)
        {
            records[index].SetPointer("next", index + 1 < places.size() ? places[index + 1] : 0);
            records[index].SetPointer("prev", index > 0 ? places[index - 1] : 0);
            this->builder.Add({}, places[index], records[index]);
        }
    }

    static void SetList(NRecord& record, const QByteArray& field, const std::vector<quint64>& places)
    {
        record.SetPointer(field + ".first", places.empty() ? 0 : places.front());
        record.SetPointer(field + ".last", places.empty() ? 0 : places.back());
    }

    void AddImage(const NModelInput::NImage& image)
    {
        constexpr int FROM_FILE = 1;
        constexpr int IS_STRAIGHT = 0;
        const quint64 place = this->builder.GetPlace();
        const quint64 packed = this->builder.GetPlace();
        const quint64 entry = this->builder.GetPlace();
        const quint64 data = this->builder.GetPlace();
        const QByteArray path = "//" + image.name.toUtf8();
        NRecord record = MakeNamed("Image", "IM", image.name);
        record.SetText("name", path);
        record.Set("source", FROM_FILE);
        record.SetPointer("packedfile", packed);
        SetList(record, "packedfiles", { entry });
        record.Set("aspx", 1);
        record.Set("aspy", 1);
        record.Set("alpha_mode", IS_STRAIGHT);
        record.SetText("colorspace_settings.name", "sRGB");
        this->builder.Add("IM", place, record);
        NRecord file = this->builder.Make("PackedFile");
        file.Set("size", static_cast<double>(image.data.size()));
        file.SetPointer("data", data);
        std::vector<NRecord> entries{ this->builder.Make("ImagePackedFile") };
        entries.front().SetPointer("packedfile", packed);
        entries.front().SetText("filepath", path);
        AddList({ entry }, entries);
        this->builder.Add({}, packed, file);
        this->builder.AddData(data, std::span(reinterpret_cast<const quint8*>(image.data.constData()), static_cast<size_t>(image.data.size())));
        this->images.push_back(place);
    }

    [[nodiscard]] std::vector<quint64> AddSockets(const std::vector<NSocket>& sockets, bool isOutput)
    {
        constexpr int IS_OUTPUT = 2;
        constexpr int IS_INPUT = 1;
        constexpr int MANY_LINKS = 4095;
        static constexpr std::array IDS{ "NodeSocketFloat", "NodeSocketVector", "NodeSocketColor", "NodeSocketShader" };
        std::vector<quint64> places;
        std::vector<NRecord> records;
        std::vector<std::pair<quint64, NRecord>> values;
        for(const NSocket& socket : sockets)
        {
            NRecord record = this->builder.Make("bNodeSocket");
            record.SetText("identifier", socket.name);
            record.SetText("name", socket.name);
            record.SetText("idname", IDS[static_cast<size_t>(socket.kind)]);
            record.Set("type", socket.kind);
            record.Set("in_out", isOutput ? IS_OUTPUT : IS_INPUT);
            record.Set("limit", isOutput ? MANY_LINKS : 1);
            if(socket.kind != SHADER)
            {
                NRecord value = this->builder.Make(socket.kind == NUMBER ? "bNodeSocketValueFloat" : socket.kind == VECTOR ? "bNodeSocketValueVector"
                                                                                                                           : "bNodeSocketValueRGBA");
                const size_t count = socket.kind == NUMBER ? 1 : socket.kind == VECTOR ? 3
                                                                                       : 4;
                for(size_t part = 0; part < count; part++)
                {
                    value.Set("value", socket.value[part], part);
                }
                if(socket.kind != COLOR)
                {
                    value.Set("min", socket.kind == VECTOR ? -socket.most : 0);
                    value.Set("max", socket.most);
                }
                values.emplace_back(this->builder.GetPlace(), value);
                record.SetPointer("default_value", values.back().first);
            }
            places.push_back(this->builder.GetPlace());
            records.push_back(std::move(record));
        }
        AddList(places, records);
        for(const auto& [place, value] : values)
        {
            this->builder.Add({}, place, value);
        }
        return places;
    }

    // The nodes of a material: a picture or a color, the surface, and the output
    void AddNodes(quint64 treePlace, const NModelInput::NMaterial& material)
    {
        constexpr double LARGE = 10000;
        constexpr double MAX_REFRACTION = 1000;
        const quint64 image = material.image == NModelInput::NONE ? 0 : this->images[static_cast<size_t>(material.image)];
        const std::array<double, 4> color{ material.color[0], material.color[1], material.color[2], 1 };
        constexpr std::array<double, 4> LIGHT_GRAY{ 0.8, 0.8, 0.8, 1 };
        // All sockets of 2.80 in their order, because newer versions look for them by name.
        const std::vector<NSocket> surfaceInputs{
            { "Base Color", COLOR, color },
            { "Subsurface", NUMBER },
            { "Subsurface Radius", VECTOR, { 1, 0.2, 0.1 }, 100 },
            { "Subsurface Color", COLOR, LIGHT_GRAY },
            { "Metallic", NUMBER },
            { "Specular", NUMBER, { 0.5 } },
            { "Specular Tint", NUMBER },
            { "Roughness", NUMBER, { 0.5 } },
            { "Anisotropic", NUMBER },
            { "Anisotropic Rotation", NUMBER },
            { "Sheen", NUMBER },
            { "Sheen Tint", NUMBER, { 0.5 } },
            { "Clearcoat", NUMBER },
            { "Clearcoat Roughness", NUMBER, { 0.03 } },
            { "IOR", NUMBER, { 1.45 }, MAX_REFRACTION },
            { "Transmission", NUMBER },
            { "Transmission Roughness", NUMBER },
            { "Emission", COLOR, { 0, 0, 0, 1 } },
            { "Alpha", NUMBER, { material.alpha } },
            { "Normal", VECTOR, {}, 1 },
            { "Clearcoat Normal", VECTOR, {}, 1 },
            { "Tangent", VECTOR, {}, 1 },
        };
        struct NKind
        {
            const char* id;
            const char* name;
            int type;
            double x;
            double width;
            std::vector<NSocket> inputs;
            std::vector<NSocket> outputs;
            quint64 image = 0;
        };
        std::vector<NKind> kinds{
            { "ShaderNodeOutputMaterial", "Material Output", 124, 300, 140, { { "Surface", SHADER }, { "Volume", SHADER }, { "Displacement", VECTOR, {}, 1 } }, {} },
            { "ShaderNodeBsdfPrincipled", "Principled BSDF", 193, 10, 240, surfaceInputs, { { "BSDF", SHADER } } },
        };
        if(image != 0)
        {
            kinds.push_back({ "ShaderNodeTexImage", "Image Texture", 143, -300, 240, { { "Vector", VECTOR, {}, LARGE } }, { { "Color", COLOR }, { "Alpha", NUMBER } }, image });
        }
        std::vector<NNode> nodes;
        std::vector<quint64> places;
        for(size_t index = 0; index < kinds.size(); index++)
        {
            places.push_back(this->builder.GetPlace());
        }
        // The tree has to come first, but it needs to know its links.
        std::vector<quint64> links;
        for(size_t index = 1; index < kinds.size(); index++)
        {
            links.push_back(this->builder.GetPlace());
        }
        NRecord tree = this->builder.Make("bNodeTree");
        tree.SetText("id.name", "NTShader Nodetree");
        tree.SetText("idname", "ShaderNodeTree");
        tree.Set("id.us", 1);
        constexpr int IS_INSIDE = 0x400;
        tree.Set("id.flag", IS_INSIDE);
        tree.Set("init", 1);
        SetList(tree, "nodes", places);
        SetList(tree, "links", links);
        this->builder.Add({}, treePlace, tree);

        std::vector<std::pair<std::vector<quint64>, std::vector<quint64>>> sockets;
        for(size_t index = 0; index < kinds.size(); index++)
        {
            const NKind& kind = kinds[index];
            std::vector<quint64> inputs = AddSockets(kind.inputs, false);
            std::vector<quint64> outputs = AddSockets(kind.outputs, true);
            constexpr double TOP = 300;
            constexpr double HEIGHT = 100;
            NRecord node = this->builder.Make("bNode");
            node.SetText("name", kind.name);
            node.SetText("idname", kind.id);
            node.Set("type", kind.type);
            node.Set("locx", kind.x);
            node.Set("locy", TOP);
            node.Set("width", kind.width);
            node.Set("height", HEIGHT);
            node.Set("color", { 0.608, 0.608, 0.608 });
            constexpr int IS_ACTIVE_OUTPUT = 64;
            constexpr int HAS_OPTIONS = 2;
            node.Set("flag", HAS_OPTIONS | (index == 0 ? IS_ACTIVE_OUTPUT : 0));
            node.SetPointer("next", index + 1 < places.size() ? places[index + 1] : 0);
            node.SetPointer("prev", index > 0 ? places[index - 1] : 0);
            SetList(node, "inputs", inputs);
            SetList(node, "outputs", outputs);
            const quint64 storage = kind.image == 0 ? 0 : this->builder.GetPlace();
            node.SetPointer("id", kind.image);
            node.SetPointer("storage", storage);
            this->builder.Add({}, places[index], node);
            if(storage != 0)
            {
                NRecord settings = this->builder.Make("NodeTexImage");
                settings.Set("base.tex_mapping.size", { 1, 1, 1 });
                settings.Set("base.tex_mapping.projx", 1);
                settings.Set("base.tex_mapping.projy", 2);
                settings.Set("base.tex_mapping.projz", 3);
                settings.Set("base.color_mapping.bright", 1);
                settings.Set("base.color_mapping.contrast", 1);
                settings.Set("base.color_mapping.saturation", 1);
                settings.Set("base.color_mapping.blend_color", { 0.8, 0.8, 0.8 });
                settings.Set("iuser.sfra", 1);
                this->builder.Add({}, storage, settings);
            }
            sockets.emplace_back(std::move(inputs), std::move(outputs));
        }
        std::vector<NRecord> records;
        for(size_t index = 1; index < kinds.size(); index++)
        {
            constexpr int IS_VALID = 2;
            NRecord link = this->builder.Make("bNodeLink");
            link.SetPointer("fromnode", places[index]);
            link.SetPointer("tonode", places[index - 1]);
            link.SetPointer("fromsock", sockets[index].second.front());
            link.SetPointer("tosock", sockets[index - 1].first.front());
            link.Set("flag", IS_VALID);
            records.push_back(std::move(link));
        }
        AddList(links, records);
    }

    void AddMaterial(const NModelInput::NMaterial& material)
    {
        constexpr int BLENDS = 5;
        constexpr double HALF = 0.5;
        const quint64 place = this->builder.GetPlace();
        const quint64 tree = this->builder.GetPlace();
        NRecord record = MakeNamed("Material", "MA", material.name);
        record.Set("r", material.color[0]);
        record.Set("g", material.color[1]);
        record.Set("b", material.color[2]);
        record.Set("a", material.alpha);
        record.Set("specr", 1);
        record.Set("specg", 1);
        record.Set("specb", 1);
        record.Set("spec", HALF);
        record.Set("roughness", HALF);
        record.Set("alpha_threshold", HALF);
        record.Set("use_nodes", 1);
        record.Set("blend_shadow", 1);
        record.Set("blend_method", material.alpha < 1 ? BLENDS : 0);
        record.SetPointer("nodetree", tree);
        this->builder.Add("MA", place, record);
        AddNodes(tree, material);
        this->materials.push_back(place);
    }

    void AddMesh(const NModelInput::NMesh& mesh)
    {
        constexpr size_t MIN_CORNERS = 3;
        constexpr int IS_SMOOTH = 1;
        constexpr int KIND_POINTS = 0;
        constexpr int KIND_EDGES = 3;
        constexpr int KIND_COORDS = 16;
        constexpr int KIND_COLORS = 17;
        constexpr int KIND_FACES = 25;
        constexpr int KIND_CORNERS = 26;
        const NModelMesh& shape = mesh.shape;
        std::map<int, int> materialSlots; // of the materials of this mesh
        QHash<quint64, quint32> edgeNumbers;
        std::vector<NRecord> edges;
        std::vector<NRecord> corners;
        std::vector<NRecord> coords;
        std::vector<NRecord> colors;
        std::vector<NRecord> faces;
        std::vector<std::array<double, 3>> normals(shape.points.size());
        const auto getEdge = [this, &edgeNumbers, &edges](quint32 first, quint32 second)
        {
            constexpr int IS_DRAWN = 0x22;
            const quint64 key = quint64{ std::min(first, second) } << 32 | std::max(first, second);
            const auto known = edgeNumbers.constFind(key);
            const quint32 number = known == edgeNumbers.cend() ? static_cast<quint32>(edges.size()) : *known;
            if(known == edgeNumbers.cend())
            {
                NRecord edge = this->builder.Make("MEdge");
                edge.Set("v1", first);
                edge.Set("v2", second);
                edge.Set("flag", IS_DRAWN);
                edges.push_back(std::move(edge));
                edgeNumbers.insert(key, number);
            }
            return number;
        };
        size_t start = 0;
        for(const NModelMesh::NFace& face : shape.faces)
        {
            const size_t size = face.end - start;
            if(size < MIN_CORNERS)
            {
                if(size == 2)
                {
                    static_cast<void>(getEdge(shape.corners[start].point, shape.corners[start + 1].point));
                }
                start = face.end;
                continue;
            }
            const auto [slot, isNew] = materialSlots.emplace(face.material, static_cast<int>(materialSlots.size()));
            const std::array<double, 3> normal = GetNormal(shape, start, face.end);
            NRecord record = this->builder.Make("MPoly");
            record.Set("loopstart", static_cast<double>(corners.size()));
            record.Set("totloop", static_cast<double>(size));
            record.Set("mat_nr", slot->second);
            record.Set("flag", IsSmooth(shape, start, face.end, normal) ? IS_SMOOTH : 0);
            faces.push_back(std::move(record));
            for(size_t place = start; place < face.end; place++)
            {
                const NModelMesh::NCorner& corner = shape.corners[place];
                const quint32 next = shape.corners[place + 1 < face.end ? place + 1 : start].point;
                NRecord loop = this->builder.Make("MLoop");
                loop.Set("v", corner.point);
                for(size_t axis = 0; axis < normal.size(); axis++)
                {
                    normals[corner.point][axis] += normal[axis];
                }
                loop.Set("e", getEdge(corner.point, next));
                corners.push_back(std::move(loop));
                if(!shape.coords.empty())
                {
                    NRecord coord = this->builder.Make("MLoopUV");
                    if(corner.coord != NModelMesh::NONE)
                    {
                        coord.Set("uv", shape.coords[corner.coord][0], 0);
                        coord.Set("uv", shape.coords[corner.coord][1], 1);
                    }
                    coords.push_back(std::move(coord));
                }
                if(!shape.colors.empty())
                {
                    constexpr double MAX_COLOR = 255;
                    static constexpr std::array PARTS{ "r", "g", "b" };
                    NRecord color = this->builder.Make("MLoopCol");
                    for(size_t part = 0; part < PARTS.size(); part++)
                    {
                        color.Set(PARTS[part], std::round(std::clamp<double>(shape.colors[corner.point][part], 0, 1) * MAX_COLOR));
                    }
                    color.Set("a", MAX_COLOR);
                    colors.push_back(std::move(color));
                }
            }
            start = face.end;
        }
        std::vector<NRecord> points;
        for(size_t number = 0; number < shape.points.size(); number++)
        {
            constexpr double MAX_NORMAL = std::numeric_limits<qint16>::max();
            const std::array<float, 3>& point = shape.points[number];
            const std::array<double, 3>& normal = normals[number];
            const double length = std::hypot(normal[0], normal[1], normal[2]);
            const double scale = length > 0 ? MAX_NORMAL / length : 0;
            NRecord record = this->builder.Make("MVert");
            record.Set("co", { point[0], point[1], point[2] });
            record.Set("no", { normal[0] * scale, normal[1] * scale, normal[2] * scale });
            points.push_back(std::move(record));
        }

        const quint64 objectPlace = this->builder.GetPlace();
        const quint64 meshPlace = this->builder.GetPlace();
        std::vector<quint64> used(materialSlots.size());
        for(const auto& [material, slot] : materialSlots)
        {
            used[static_cast<size_t>(slot)] = this->materials[this->model.GetMaterialNumber(material)];
        }
        const quint64 objectMaterials = used.empty() ? 0 : this->builder.GetPlace();
        const quint64 objectBits = used.empty() ? 0 : this->builder.GetPlace();
        AddObject(mesh.name, objectPlace, meshPlace, objectMaterials, objectBits, used.size());

        struct NLayer
        {
            const char* list;
            const char* field; // the pointer of old versions to the same data
            int kind;
            const char* name;
            const std::vector<NRecord>* records;
            quint64 place = 0;
            quint64 layerPlace = 0;
        };
        std::vector<NLayer> layers{
            { "vdata", "mvert", KIND_POINTS, "", &points },
            { "edata", "medge", KIND_EDGES, "", &edges },
            { "pdata", "mpoly", KIND_FACES, "", &faces },
            { "ldata", "mloop", KIND_CORNERS, "", &corners },
            { "ldata", nullptr, KIND_COORDS, "UVMap", &coords },
            { "ldata", nullptr, KIND_COLORS, "Col", &colors },
        };
        std::erase_if(layers, [](const NLayer& layer)
                      {
                          return layer.records->empty();
                      });
        NRecord record = MakeNamed("Mesh", "ME", mesh.name);
        record.Set("totvert", static_cast<double>(points.size()));
        record.Set("totedge", static_cast<double>(edges.size()));
        record.Set("totpoly", static_cast<double>(faces.size()));
        record.Set("totloop", static_cast<double>(corners.size()));
        record.Set("act_face", -1);
        record.Set("size", { 1, 1, 1 });
        record.Set("texflag", 1); // the program finds the size
        record.Set("smoothresh", std::numbers::pi / 6);
        record.Set("subdiv", 1);
        record.Set("subdivr", 1);
        record.Set("totcol", static_cast<double>(used.size()));
        const quint64 meshMaterials = used.empty() ? 0 : this->builder.GetPlace();
        record.SetPointer("mat", meshMaterials);
        std::map<QByteArray, std::vector<NRecord>> lists;
        std::map<QByteArray, quint64> listPlaces;
        for(NLayer& layer : layers)
        {
            layer.place = this->builder.GetPlace();
            if(layer.field != nullptr)
            {
                record.SetPointer(layer.field, layer.place);
            }
            NRecord entry = this->builder.Make("CustomDataLayer");
            entry.Set("type", layer.kind);
            entry.SetText("name", layer.name);
            entry.SetPointer("data", layer.place);
            lists[layer.list].push_back(std::move(entry));
        }
        for(const auto& [list, entries] : lists)
        {
            const quint64 place = this->builder.GetPlace();
            listPlaces.emplace(list, place);
            record.SetPointer(list + ".layers", place);
            record.Set(list + ".totlayer", static_cast<double>(entries.size()));
            record.Set(list + ".maxlayer", static_cast<double>(entries.size()));
        }
        this->builder.Add("ME", meshPlace, record);
        for(const auto& [list, entries] : lists)
        {
            this->builder.Add({}, listPlaces.at(list), entries);
        }
        for(const NLayer& layer : layers)
        {
            this->builder.Add({}, layer.place, *layer.records);
        }
        if(!used.empty())
        {
            this->builder.AddPointers(meshMaterials, used);
        }
        this->objects.push_back(objectPlace);
    }

    // The direction of a face, as long as the face is large
    [[nodiscard]] static std::array<double, 3> GetNormal(const NModelMesh& shape, size_t start, size_t end)
    {
        std::array<double, 3> normal{};
        for(size_t place = start; place < end; place++)
        {
            const std::array<float, 3>& point = shape.points[shape.corners[place].point];
            const std::array<float, 3>& next = shape.points[shape.corners[place + 1 < end ? place + 1 : start].point];
            for(size_t axis = 0; axis < normal.size(); axis++)
            {
                const size_t second = (axis + 1) % normal.size();
                const size_t third = (axis + 2) % normal.size();
                normal[axis] += (double{ point[second] } - next[second]) * (double{ point[third] } + next[third]);
            }
        }
        return normal;
    }

    // Faces look round if a corner points in another direction than the face.
    [[nodiscard]] static bool IsSmooth(const NModelMesh& shape, size_t start, size_t end, const std::array<double, 3>& normal)
    {
        constexpr double MIN_COSINE = 0.9999;
        const double length = std::hypot(normal[0], normal[1], normal[2]);
        bool isSmooth = false;
        for(size_t place = start; place < end && length > 0; place++)
        {
            const quint32 number = shape.corners[place].normal;
            if(number != NModelMesh::NONE)
            {
                const std::array<float, 3>& corner = shape.normals[number];
                const double size = std::hypot(corner[0], corner[1], corner[2]);
                const double cosine = (normal[0] * corner[0] + normal[1] * corner[1] + normal[2] * corner[2]) / (length * size);
                isSmooth = isSmooth || (size > 0 && cosine < MIN_COSINE);
            }
        }
        return isSmooth;
    }

    void AddObject(const QString& name, quint64 place, quint64 mesh, quint64 materialList, quint64 bits, size_t materialCount)
    {
        constexpr int KIND_MESH = 1;
        constexpr int SHOWS_TEXTURE = 5;
        NRecord record = MakeNamed("Object", "OB", name);
        record.Set("type", KIND_MESH);
        record.SetPointer("data", mesh);
        record.SetPointer("mat", materialList);
        record.SetPointer("matbits", bits);
        record.Set("totcol", static_cast<double>(materialCount));
        record.Set("actcol", materialCount > 0 ? 1 : 0);
        record.Set("size", { 1, 1, 1 });
        record.Set("dscale", { 1, 1, 1 });
        record.Set("quat", 1);
        record.Set("dquat", 1);
        record.Set("rotAxis", 1, 1);
        record.Set("drotAxis", 1, 1);
        record.Set("parentinv", { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 });
        record.Set("rotmode", 1);
        record.Set("dt", SHOWS_TEXTURE);
        record.Set("empty_drawtype", 2);
        record.Set("empty_drawsize", 1);
        record.Set("col", { 1, 1, 1, 1 });
        record.Set("dupfacesca", 1);
        this->builder.Add("OB", place, record);
        if(materialCount > 0)
        {
            this->builder.AddPointers(materialList, std::vector<quint64>(materialCount));
            this->builder.AddData(bits, std::vector<quint8>(materialCount));
        }
    }

    void AddCollection()
    {
        this->collectionPlace = this->builder.GetPlace();
        std::vector<quint64> places;
        std::vector<NRecord> records;
        for(const quint64 object : this->objects)
        {
            places.push_back(this->builder.GetPlace());
            records.push_back(this->builder.Make("CollectionObject"));
            records.back().SetPointer("ob", object);
        }
        NRecord record = MakeNamed("Collection", "GR", QStringLiteral("Collection"));
        SetList(record, "gobject", places);
        this->builder.Add("GR", this->collectionPlace, record);
        AddList(places, records);
    }

    void AddScene()
    {
        const quint64 tools = this->builder.GetPlace();
        const quint64 layer = this->builder.GetPlace();
        const quint64 top = this->builder.GetPlace();
        const quint64 topEntry = this->builder.GetPlace();
        const quint64 entry = this->builder.GetPlace();
        const quint64 child = this->builder.GetPlace();
        NRecord scene = MakeNamed("Scene", "SC", QStringLiteral("Scene"));
        scene.SetPointer("toolsettings", tools);
        SetList(scene, "view_layers", { layer });
        scene.SetPointer("master_collection", top);
        SetRender(scene);
        // How the light gets in while a picture is taken: always the same
        const quint64 curve = this->builder.GetPlace();
        constexpr int CLIPS = 1;
        scene.Set("r.mblur_shutter_curve.flag", CLIPS);
        for(const QByteArray& area : { QByteArrayLiteral("curr"), QByteArrayLiteral("clipr") })
        {
            scene.Set("r.mblur_shutter_curve." + area + ".xmax", 1);
            scene.Set("r.mblur_shutter_curve." + area + ".ymax", 1);
        }
        scene.Set("r.mblur_shutter_curve.white", { 1, 1, 1 });
        scene.Set("r.mblur_shutter_curve.bwmul", { 1, 1, 1 });
        scene.Set("r.mblur_shutter_curve.cm.totpoint", 2);
        scene.SetPointer("r.mblur_shutter_curve.cm.curve", curve);
        this->builder.Add("SC", this->scenePlace, scene);
        std::vector<NRecord> points(2, this->builder.Make("CurveMapPoint"));
        points[0].Set("y", 1);
        points[1].Set("x", 1);
        points[1].Set("y", 1);
        this->builder.Add({}, curve, points);

        NRecord toolSettings = this->builder.Make("ToolSettings");
        constexpr int AROUND_MIDDLE = 3;
        toolSettings.Set("object_flag", 1);
        toolSettings.Set("transform_pivot_point", AROUND_MIDDLE);
        toolSettings.Set("annotate_thickness", 3);
        toolSettings.Set("doublimit", 0.001);
        toolSettings.Set("vgroup_weight", 1);
        toolSettings.Set("selectmode", 1);
        toolSettings.Set("proportional_size", 1);
        toolSettings.Set("select_thresh", 0.01);
        this->builder.Add({}, tools, toolSettings);

        NRecord master = this->builder.Make("Collection");
        constexpr int IS_INSIDE = 0x400;
        master.SetText("id.name", "GRMaster Collection");
        master.Set("id.flag", IS_INSIDE);
        master.Set("id.us", 1);
        SetList(master, "children", { child });
        this->builder.Add({}, top, master);
        std::vector<NRecord> children{ this->builder.Make("CollectionChild") };
        children.front().SetPointer("collection", this->collectionPlace);
        AddList({ child }, children);

        constexpr int IS_USED = 1 | 2; // and rendered
        constexpr int ALL_KINDS = 0x7FFF;
        constexpr int DEFAULT_PASSES = 3;
        std::vector<NRecord> layers{ this->builder.Make("ViewLayer") };
        layers.front().SetText("name", "View Layer");
        layers.front().Set("flag", IS_USED);
        layers.front().Set("layflag", ALL_KINDS);
        layers.front().Set("passflag", DEFAULT_PASSES);
        layers.front().Set("pass_alpha_threshold", 0.5);
        SetList(layers.front(), "layer_collections", { topEntry });
        layers.front().SetPointer("active_collection", entry);
        AddList({ layer }, layers);
        std::vector<NRecord> tops{ this->builder.Make("LayerCollection") };
        tops.front().SetPointer("collection", top);
        SetList(tops.front(), "layer_collections", { entry });
        AddList({ topEntry }, tops);
        std::vector<NRecord> entries{ this->builder.Make("LayerCollection") };
        entries.front().SetPointer("collection", this->collectionPlace);
        AddList({ entry }, entries);
    }

    // The usual settings of a new scene
    static void SetRender(NRecord& scene)
    {
        static const std::vector<std::pair<QByteArray, double>> VALUES{
            { "r.im_format.imtype", 17 },
            { "r.im_format.depth", 2 }, // stands for 8 bits
            { "r.im_format.planes", 32 },
            { "r.im_format.quality", 90 },
            { "r.im_format.compress", 15 },
            { "r.im_format.view_settings.gamma", 1 },
            { "r.mode", 0x80000000 },            // keeps old pictures
            { "r.scemode", 0x10 | 0x01 | 0x40 }, // names with a suffix, and both kinds of effects
            { "r.border.xmax", 1 },
            { "r.border.ymax", 1 },
            { "r.bake_filter", 16 },
            { "r.bake_samples", 256 },
            { "r.cfra", 1 },
            { "r.sfra", 1 },
            { "r.efra", 250 },
            { "r.images", 100 },
            { "r.framapto", 100 },
            { "r.framelen", 1 },
            { "r.frame_step", 1 },
            { "r.size", 100 },
            { "r.frs_sec", 24 },
            { "r.xsch", 1920 },
            { "r.ysch", 1080 },
            { "r.tilex", 256 },
            { "r.tiley", 256 },
            { "r.xasp", 1 },
            { "r.yasp", 1 },
            { "r.frs_sec_base", 1 },
            { "r.gauss", 1.5 },
            { "r.color_mgt_flag", 1 },
            { "r.dither_intensity", 1 },
            { "r.simplify_subsurf", 6 },
            { "r.simplify_subsurf_render", 6 },
            { "r.simplify_particles", 1 },
            { "r.simplify_particles_render", 1 },
            { "r.unit_line_thickness", 1 },
            { "r.preview_pixel_size", 0 },
            { "audio.mixrate", 48000 },
            { "audio.main", 1 },
            { "audio.speed_of_sound", 343.3 },
            { "audio.doppler_factor", 1 },
            { "audio.distance_model", 2 },
            { "audio.volume", 1 },
            { "unit.scale_length", 1 },
            { "unit.system", 1 },
            { "unit.length_unit", 3 }, // meters, kilograms, and seconds
            { "unit.mass_unit", 2 },
            { "unit.time_unit", 3 },
            { "physics_settings.flag", 1 },
            { "view_settings.gamma", 1 },
            { "eevee.gi_diffuse_bounces", 3 },
            { "eevee.gi_cubemap_resolution", 512 },
            { "eevee.gi_visibility_resolution", 32 },
            { "eevee.gi_irradiance_smoothing", 0.1 },
            { "eevee.gi_filter_quality", 1 },
            { "eevee.gi_cubemap_draw_size", 0.3 },
            { "eevee.gi_irradiance_draw_size", 0.1 },
            { "eevee.taa_samples", 16 },
            { "eevee.taa_render_samples", 64 },
            { "eevee.sss_samples", 7 },
            { "eevee.sss_jitter_threshold", 0.3 },
            { "eevee.ssr_quality", 0.25 },
            { "eevee.ssr_max_roughness", 0.5 },
            { "eevee.ssr_thickness", 0.2 },
            { "eevee.ssr_border_fade", 0.075 },
            { "eevee.ssr_firefly_fac", 10 },
            { "eevee.volumetric_start", 0.1 },
            { "eevee.volumetric_end", 100 },
            { "eevee.volumetric_tile_size", 8 },
            { "eevee.volumetric_samples", 64 },
            { "eevee.volumetric_sample_distribution", 0.8 },
            { "eevee.volumetric_shadow_samples", 16 },
            { "eevee.gtao_distance", 0.2 },
            { "eevee.gtao_factor", 1 },
            { "eevee.gtao_quality", 0.25 },
            { "eevee.bokeh_max_size", 100 },
            { "eevee.bokeh_threshold", 1 },
            { "eevee.bloom_threshold", 0.8 },
            { "eevee.bloom_knee", 0.5 },
            { "eevee.bloom_intensity", 0.05 },
            { "eevee.bloom_radius", 6.5 },
            { "eevee.motion_blur_samples", 8 },
            { "eevee.motion_blur_shutter", 0.5 },
            { "eevee.shadow_method", 1 },
            { "eevee.shadow_cube_size", 512 },
            { "eevee.shadow_cascade_size", 1024 },
            { "eevee.overscan", 3 },
            { "eevee.light_threshold", 0.01 },
        };
        for(const auto& [field, number] : VALUES)
        {
            scene.Set(field, number);
        }
        scene.Set("eevee.bloom_color", { 1, 1, 1 });
        scene.Set("physics_settings.gravity", { 0, 0, -9.81 });
        scene.Set("safe_areas.title", { 0.1, 0.05 });
        scene.Set("safe_areas.action", { 0.035, 0.035 });
        scene.Set("safe_areas.title_center", { 0.175, 0.05 });
        scene.Set("safe_areas.action_center", { 0.15, 0.05 });
        scene.SetText("r.pic", "//");
        scene.SetText("r.engine", "BLENDER_EEVEE");
        for(const QByteArray& prefix : { QByteArray(), QByteArrayLiteral("r.im_format.") })
        {
            scene.SetText(prefix + "view_settings.look", "None");
            scene.SetText(prefix + "view_settings.view_transform", "Standard");
            scene.SetText(prefix + "display_settings.display_device", "sRGB");
        }
        scene.SetText("sequencer_colorspace_settings.name", "sRGB");
    }

    const NModelInput& model;
    NBlendBuilder builder;
    QSet<QByteArray> names;
    std::vector<quint64> images;
    std::vector<quint64> materials;
    std::vector<quint64> objects;
    quint64 scenePlace = 0;
    quint64 collectionPlace = 0;
};

}

QStringList NBlendWriter::GetSuffixes() const
{
    return { QStringLiteral("blend") };
}

void NBlendWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    const NModelInput model(job, input);
    const QByteArray file = NBlendScene(model).Make();
    out.Write(file);
}

}
