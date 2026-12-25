#include "dmcresource/spider/glossary.h"

#include "dmcresource/spider/about.h"

#include <algorithm>
#include <array>
#include <set>
#include <utility>

namespace dmcresource::spider {
namespace {

// Numbers in a name stand as '#': "Bone 12" is "Bone #". Sorted. Only what the
// readers and their documents say; a field that is not understood says that.
constexpr auto kWords = std::to_array<std::pair<std::string_view, std::string_view>>({
    {"A x# - A record", "effect records of kind A"},
    {"AdapterDomain+#", "kept as it is; its meaning is not known yet"},
    {"AggregateElements", "the vertices of all its meshes together"},
    {"AlphaControl", "how solid the object is drawn; above 128: fully"},
    {"Ambient (models)", "the light that is everywhere, on characters"},
    {"Ambient (stage objects)", "the light that is everywhere, on the stage's objects"},
    {"Animated channels", "which of the camera's values change"},
    {"Attack ids", "the attacks and how many have hit shapes"},
    {"Banks", "groups of actions"},
    {"Base values", "the values before anything changes"},
    {"BitmapSource", "where the picture came from; unresolved: none is loaded here"},
    {"Blocks", "how many loose parts are described"},
    {"Bone #", "one bone"},
    {"BoundingCenter", "the middle of a ball that holds the object"},
    {"BoundingRadius", "the radius of that ball"},
    {"Bounds", "the box that holds the whole collision"},
    {"C x# - C record", "effect records of kind C"},
    {"Camera zone #", "an area with a camera of its own"},
    {"Cell references", "triangles listed in the cells; one may stand in several"},
    {"Cells", "all cells together"},
    {"Chosen for objects within", "how near an object must be for the game to take this lamp"},
    {"ClampMaxU", "across: second value"},
    {"ClampMaxV", "down: second value"},
    {"ClampMinU", "the texture's repeat, across: first value"},
    {"ClampMinV", "down: first value"},
    {"Clips", "how many events are on the time line"},
    {"Clips - # clip(s)", "the events in order"},
    {"ClosedHulls(T=#V-#)", "how many of them have no holes"},
    {"Cloth #", "one loose part: a coat tail, a belt, hair"},
    {"Colour (R, G, B)", "red, green, blue"},
    {"Command #", "one step of the script, as numbers"},
    {"Compression", "how the picture is packed"},
    {"Compression#Tracks", "curves packed in this way"},
    {"Corner #", "a corner of the area"},
    {"Cutscene clips", "what happens on the time line, and when"},
    {"DDSBytes", "the size of all pictures together"},
    {"DeclaredSlots", "places for files in the archive"},
    {"DecodeFailures", "points whose weights could not be read"},
    {"DecodedVertices", "points whose weights were read"},
    {"DescriptorOffset", "where its description starts in the file"},
    {"Diagnostics", "remarks of the Reader while reading"},
    {"DirUV", "its direction, across and down"},
    {"E x# - E record", "effect records of kind E"},
    {"Easy", "the fight used on this difficulty"},
    {"EndFrame(+#)", "its last frame; the game plays 60 in a second"},
    {"Entropy", "how mixed the bytes are: near 8 means packed or random"},
    {"EvaluationOrder", "its turn when positions are computed: a parent before its children"},
    {"Fades out at (the sphere)", "how far it reaches"},
    {"Falls on", "what this lamp lights"},
    {"Family", "a kind of file the Reader has no words for yet"},
    {"Flags", "switches of the object as one number"},
    {"Float# words", "the share that looks like numbers with a point"},
    {"Floor height", "the height the area starts at"},
    {"Floors / walls / ceilings", "triangles facing up, sideways, down"},
    {"Frames", "from which frame to which it runs"},
    {"G x# - G record", "effect records of kind G"},
    {"Gravity", "how strongly it is pulled, by direction"},
    {"Grid", "the box is cut into this many cells, so that the game looks only near"},
    {"Header", "the first bytes: what the file says of itself"},
    {"Header+#", "kept as it is; its meaning is not known yet"},
    {"Heading", "which way it faces"},
    {"Height", "in pixels"},
    {"HierarchyTopological", "every parent comes before its children"},
    {"Hull #", "one closed body that casts the shadow"},
    {"Hulls", "the bodies that cast the shadow"},
    {"Hulls(+#)", "how many bodies cast the shadow"},
    {"Ids", "the numbers the game calls them by, and their sizes"},
    {"Influences", "links between points and bones in all"},
    {"InterUV", "the pause between, across and down"},
    {"Item #", "one item that lies in the stage"},
    {"Item id", "the item's number in the game"},
    {"Joints", "the bones they move with"},
    {"Keys", "points on those curves"},
    {"Kinds", "kinds of surface"},
    {"Legacy GS CLAMP REGION_REPEAT", "how the texture repeats, in the words of the first console's graphics chip"},
    {"Legacy GS sampler", "how the texture is read, in the words of the first console's graphics chip"},
    {"LegacyResourceCode", "a number the game keeps for the file; the three below are read from it"},
    {"Length", "how long it plays"},
    {"LimitLength", "1: it cannot stretch"},
    {"Loader", "the place in the game's program that reads the bank"},
    {"LocalRotationXYZRadians", "how it is turned against its parent, in radians"},
    {"LocalTransformsComplete", "every bone has its place and turn"},
    {"LocalTransformsFinite", "none of the numbers is broken"},
    {"LocalTranslation", "where it is, measured from its parent"},
    {"M x# - M record (MOD / EFM payload + companion)", "3D models the effects use"},
    {"MOT motion", "one motion of a skeleton"},
    {"Magic", "the letters a file of this kind begins with"},
    {"Manifest end", "how the list ends"},
    {"MaxInfluencesPerVertex", "how many bones may pull one point"},
    {"MaxSpeed", "the most it may move in a frame"},
    {"MaxU", "across: second value"},
    {"MaxV", "down: second value"},
    {"Mesh #", "a piece of the surface with one texture"},
    {"MeshCount", "how many pieces its surface has"},
    {"Messages", "how many texts"},
    {"MinU", "the texture's repeat, across: first value"},
    {"MinV", "down: first value"},
    {"MipCount", "smaller copies of the picture, for a far view"},
    {"ModelCount", "how many objects are in the model"},
    {"ModelNodes(+#)", "the bones of the model it belongs to"},
    {"ModelSpacePosition", "where it is in the whole model"},
    {"Models / objects", "the objects the model is made of"},
    {"Node #", "one point that can carry an object"},
    {"NodeCount", "how many bones or nodes there are"},
    {"Normals", "which way the surface faces at each point, for light"},
    {"Object #", "one object of the model; the game can hide and show it alone"},
    {"Object material state", "how the object's surface is drawn"},
    {"ObjectBinding", "the object it carries; -1: none"},
    {"ObjectCount", "how many objects are in the file"},
    {"Objects", "the objects the geometry is made of"},
    {"OtherCompressionTracks", "curves packed in a way the Reader does not know"},
    {"P x# - P record", "effect records of kind P"},
    {"PackedRegionRepeat", "the four values in one register, as the chip took them"},
    {"Parent", "the bone or node it hangs on; -1: on none"},
    {"PayloadBytes", "the size of the picture's data"},
    {"PermutationComplete", "every bone appears exactly once"},
    {"Playback", "how to see it move"},
    {"PopulatedSlots", "places that hold a file"},
    {"Position (x, y, z)", "where the lamp is"},
    {"Printable", "the share of bytes that are letters"},
    {"Program # at #", "the course of one fight"},
    {"Programs (Prog)", "groups of sounds"},
    {"RateUV", "its rate, across and down"},
    {"Raw binary view", "the bytes as they are"},
    {"Reaches up", "how far up the area goes"},
    {"Reason", "why it is not opened as a known kind"},
    {"Record stride", "the bytes seem to repeat at this length"},
    {"Registrar", "the place in the game's program that takes this kind of record"},
    {"RotationXYZRadians", "how it is turned against its parent, in radians"},
    {"Sample rate", "sound points in a second: more is clearer"},
    {"Samples (Smpl)", "how each sound is played"},
    {"Scene hierarchy", "the nodes and which hangs on which"},
    {"SceneNodeBinding", "the node that carries this object"},
    {"SceneNodeCount", "how many nodes: points that carry the objects"},
    {"Script #", "one action: the motion it plays and what happens with it"},
    {"Scripts", "the actions in all"},
    {"ScrlType", "the way it moves"},
    {"Scroll #", "one moving texture"},
    {"SecondaryHeight", "a second height kept in its description"},
    {"SecondaryWidth", "a second width kept in its description"},
    {"SectorSpan", "its size in disc sectors of 2048 bytes"},
    {"Selectors", "the bone each point moves with"},
    {"Severity", "how serious the remark is"},
    {"Shape", "its place on the bone and its size"},
    {"Shines from (x, y, z)", "the side the light comes from"},
    {"Skeleton / hierarchy", "the bones and which hangs on which"},
    {"SkeletonNodes", "the bones of the model it was made for"},
    {"Skin weights", "which bones pull each point, and how strongly"},
    {"Sounds (Vagi)", "the recordings"},
    {"SpatialHierarchy", "the bones can be placed in space"},
    {"Spawn point #", "a place where a character appears"},
    {"SpringForce", "how strongly it springs back when stretched"},
    {"Status", "whether the Reader knows this kind of file"},
    {"Stiffness", "how strongly it returns to its shape"},
    {"T x# - T record (descriptor + DDS payload)", "pictures the effects use"},
    {"TexNo", "the number of the picture that moves"},
    {"Texture #", "one picture"},
    {"Texture binding", "which picture the mesh is given"},
    {"TextureCount", "how many pictures there are"},
    {"TextureFilter", "linear: the texture is smoothed"},
    {"TextureIndex", "the number of its picture in the texture set"},
    {"TextureSlot", "the number of its picture in the texture set"},
    {"TextureSlotCount", "how many pictures the geometry asks for"},
    {"Textures", "the pictures"},
    {"TimeUV", "the time of the movement in frames, across and down"},
    {"TopologyBreakWords", "one word a point: where a strip of triangles ends"},
    {"TopologyFlagMask", "the flags met in those words"},
    {"TotalVertices", "the vertices of all its meshes together"},
    {"Tracks", "curves in all: one for every bone and direction that moves"},
    {"Transform", "its place and turn"},
    {"Translation", "how far it is moved from its parent"},
    {"TranslationMagnitude", "the length of that move"},
    {"Triangle-plane records", "triangles the game tests for contact"},
    {"Triangles", "the faces between the points"},
    {"UVs", "where each point lies on the texture"},
    {"V x# - V record (P/E/G/V composite dispatch)", "effects put together from the others"},
    {"Version", "the version written in the file"},
    {"Vertices", "points of the surface"},
    {"Width", "in pixels"},
    {"Wind", "a steady push, by direction"},
    {"WindLocal", "1: the push turns with the body"},
    {"WindParent", "the bone it turns with"},
    {"WorldComposition", "how a bone's place follows from its parent's"},
    {"WorldTranslation", "where it is in the whole stage"},
    {"Zero bytes", "the share of empty bytes"},
    {"eye x", "where the camera stands"},
    {"fov (deg)", "how wide it sees, in degrees"},
    {"group x", "a shift of the whole camera path"},
    {"hull #", "one closed body that casts the shadow"},
    {"part_count", "how many models are joined"},
    {"placement", "how they are joined: on a bone or where they lie"},
    {"roll (deg)", "how it is tilted, in degrees"},
    {"source_format", "the kind of file it came from"},
    {"target x", "where the camera looks"},
    {"texture_slot_base", "the first picture that belongs to this part"},
    {"texture_slot_span", "how many pictures belong to this part"},
});
static_assert(std::ranges::is_sorted(kWords, {}, &std::pair<std::string_view, std::string_view>::first));

constexpr bool digit(char c) { return c >= '0' && c <= '9'; }
constexpr bool hex(char c) { return digit(c) || (c >= 'A' && c <= 'F') || (c >= 'a' && c <= 'f'); }

// The name a line of the tree begins with, its numbers as '#'.
std::string name_of(std::string_view line) {
    line.remove_prefix(std::min(line.find_first_not_of(' '), line.size()));
    for (const std::string_view end : {": ", "  @", "  ["}) line = line.substr(0, line.find(end));
    std::string out;
    for (std::size_t i = 0; i < line.size();) {
        if (!digit(line[i])) {
            out += line[i++];
            continue;
        }
        const bool wide = line[i] == '0' && i + 1U < line.size() && line[i + 1U] == 'x';
        if (wide) i += 2U;
        while (i < line.size() && (wide ? hex(line[i]) : digit(line[i]))) ++i;
        out += '#';
    }
    return out;
}

}  // namespace

std::string_view field_words(std::string_view line) {
    const auto name = name_of(line);
    // "Family: PTX" says what a PTX is.
    if (name == "Family") {
        const auto kind = line.substr(std::min(line.find(": ") + 2U, line.size()));
        if (const auto words = format_words(format_of(kind.substr(0, kind.find("  [")))); !words.sentence.empty() && words.what != "unknown file") return words.sentence;
    }
    const auto at = std::ranges::lower_bound(kWords, std::string_view{name}, {}, &std::pair<std::string_view, std::string_view>::first);
    return at != kWords.end() && at->first == name ? at->second : std::string_view{};
}

std::string explained(std::string_view tree) {
    std::string out;
    out.reserve(tree.size() + 8192U);
    std::set<std::string_view> said;
    while (!tree.empty()) {
        const auto end = std::min(tree.find('\n'), tree.size());
        const auto line = tree.substr(0, end);
        out += line;
        if (const auto words = field_words(line); !words.empty() && said.insert(words).second) (out += "  \xE2\x80\x94 ") += words;
        if (end < tree.size()) out += '\n';
        tree.remove_prefix(std::min(end + 1U, tree.size()));
    }
    return out;
}

}  // namespace dmcresource::spider
