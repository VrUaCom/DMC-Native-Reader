// The model handed to Blender: the glTF file, the notes beside it, the PNG
// writer, and starting a (pretended) Blender. The model is the guide's robot.

#define main make_samples_main
#include "../../../../tools/samples/make_samples.cpp"
#undef main

#include <cassert>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <thread>

#include "dmcresource/motion/motion_player.h"
#include "dmcresource/resource_session.h"
#include "dmcresource/slot_inflate.h"
#include "dmcresource/spider/blender.h"
#include "dmcresource/spider/session_actions.h"

namespace blender = dmcresource::spider::blender;
namespace fs = std::filesystem;

namespace {

std::uint32_t word(const std::vector<std::uint8_t>& from, std::size_t at) {
    assert(at + 4 <= from.size());
    std::uint32_t v = 0;
    std::memcpy(&v, from.data() + at, 4);
    return v;
}

std::size_t count(const std::string& text, const std::string& what) {
    std::size_t n = 0;
    for (std::size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + what.size())) ++n;
    return n;
}

void test_png() {
    for (const auto [w, h] : {std::pair{1U, 1U}, std::pair{3U, 2U}, std::pair{64U, 33U}}) {
        std::vector<std::uint8_t> picture(static_cast<std::size_t>(w) * h * 4U);
        for (std::size_t i = 0; i < picture.size(); ++i) picture[i] = static_cast<std::uint8_t>(i % 4U == 3U ? 255U : (i * i / 7U + i / 64U) & 0xFFU);
        const auto png = blender::encode_png(picture.data(), w, h);
        assert(png.size() > 57 && std::memcmp(png.data() + 1, "PNG", 3) == 0 && std::memcmp(png.data() + 37, "IDAT", 4) == 0);
        const std::size_t size = (static_cast<std::size_t>(png[33]) << 24U) | (static_cast<std::size_t>(png[34]) << 16U) | (static_cast<std::size_t>(png[35]) << 8U) | png[36];
        const auto rows = dmcresource::slot_inflate::inflate_zlib(std::span{png}.subspan(41, size), 1U << 20U);
        assert(rows && rows->size() == (static_cast<std::size_t>(w) * 4U + 1U) * h);
        // Undo the filters.
        const std::size_t stride = static_cast<std::size_t>(w) * 4U;
        std::vector<std::uint8_t> back(picture.size());
        for (std::size_t y = 0; y < h; ++y)
            for (std::size_t x = 0; x < stride; ++x) {
                const int kind = (*rows)[y * (stride + 1U)];
                const int a = x >= 4U ? back[y * stride + x - 4U] : 0, b = y > 0U ? back[(y - 1U) * stride + x] : 0, c = x >= 4U && y > 0U ? back[(y - 1U) * stride + x - 4U] : 0;
                const int pa = std::abs(b - c), pb = std::abs(a - c), pc = std::abs(a + b - 2 * c);
                const int guess = kind == 1 ? a : kind == 2 ? b : kind == 4 ? (pa <= pb && pa <= pc ? a : pb <= pc ? b : c) : 0;
                back[y * stride + x] = static_cast<std::uint8_t>((*rows)[y * (stride + 1U) + 1U + x] + guess);
            }
        assert(back == picture);
    }
    const std::uint8_t one[4]{};
    assert(blender::encode_png(nullptr, 1, 1).empty() && blender::encode_png(one, 0, 1).empty());
}

blender::Handoff test_model() {
    assert(blender::make(nullptr, "x", 0.0F).files.empty());
    const auto bytes = robot();
    auto opened = dmcresource::spider::actions::open_resource("robot.pac", reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size());
    assert(opened.session);
    auto* session = opened.session.get();
    const auto still = blender::make(session, "robot.pac", std::numeric_limits<float>::quiet_NaN());
    assert(still.files.size() == 3 && still.frames == 0 && still.joints > 1 && still.fixed_parts == 0 && still.textures > 0);
    assert(still.triangles == session->render_mesh.indices.size() / 3U);

    assert(dmcresource::motion::load_library_motion(session, 0).ok);
    assert(dmcresource::motion::apply_motion_frame(session, 7.0F));
    const auto before = session->render_mesh.vertices;
    // The sample's motion moves the model, not only its skeleton.
    float moved = 0.0F;
    assert(dmcresource::motion::apply_motion_frame(session, 20.0F));
    for (std::size_t i = 0; i < before.size(); ++i) moved = std::max(moved, std::fabs(before[i].z - session->render_mesh.vertices[i].z));
    assert(moved > 5.0F && dmcresource::motion::apply_motion_frame(session, 7.0F));
    auto moving = blender::make(session, "folder/r\xC3\xB6" "bot\".pac", 7.0F);
    assert(moving.frames == static_cast<std::size_t>(dmcresource::motion::motion_end_frame(session)) + 1U && moving.fixed_parts == 0);
    for (std::size_t i = 0; i < before.size(); ++i) assert(std::fabs(before[i].x - session->render_mesh.vertices[i].x) < 1e-3F);

    // The container, and that the JSON counts what the summary says.
    const auto& glb = moving.files[0];
    assert(glb.name == "r\xC3\xB6" "bot_.pac.glb");
    assert(word(glb.bytes, 0) == 0x46546C67U && word(glb.bytes, 4) == 2U && word(glb.bytes, 8) == glb.bytes.size());
    const std::size_t size = word(glb.bytes, 12);
    assert(size % 4U == 0U && word(glb.bytes, 24U + size) == 0x004E4942U && 28U + size + word(glb.bytes, 20U + size) == glb.bytes.size());
    const std::string json(glb.bytes.begin() + 20, glb.bytes.begin() + 20 + static_cast<std::ptrdiff_t>(size));
    assert(count(json, "\"mimeType\":\"image/png\"") == moving.textures && count(json, "\"mesh\":") == moving.objects);
    assert(count(json, "\"inverseBindMatrices\"") >= 1 && count(json, "\"animations\"") == 1 && count(json, "\"path\":\"rotation\"") >= 1);
    assert(json.find("nan") == std::string::npos && json.find("inf") == std::string::npos);

    const std::string notes(moving.files[1].bytes.begin(), moving.files[1].bytes.end());
    assert(moving.files[1].name == "handoff.json" && notes.find("dmc.blender-handoff/1") != std::string::npos);
    assert(notes.find(session->receipts.at(0)->sha256) != std::string::npos);
    const std::string script(moving.files[2].bytes.begin(), moving.files[2].bytes.end());
    assert(moving.files[2].name == "open_in_blender.py" && script.find("import_scene.gltf") != std::string::npos);
    return moving;
}

void test_start(const blender::Handoff& handoff) {
    const fs::path folder = fs::temp_directory_path() / fs::path{u8"dmc blender \u0442\u0435\u0441\u0442"};
    std::error_code error;
    fs::remove_all(folder, error);
    std::string why;
    assert(!blender::write({}, folder, &why));
    assert(blender::write(handoff, folder, &why) && blender::result(folder).empty());
    assert(fs::file_size(folder / "handoff.json") == handoff.files[1].bytes.size());
    assert(!blender::open(folder / "nothing", folder, &why) && !why.empty());
    { std::ofstream(folder / "blender_result.txt") << "ok: opened\r\n"; }
    assert(blender::result(folder) == "opened");
    assert(blender::write(handoff, folder, &why) && blender::result(folder).empty());  // the last answer is gone
#if !defined(_WIN32)
    // A program in its place: it gets the script, and what it says comes back.
    const fs::path place = folder / "Blender 4.10";
    fs::create_directories(place);
    { std::ofstream(place / "blender") << "#!/bin/sh\n[ \"$3\" = --python ] && [ -f \"$4\" ] && echo 'ok: started' > \"$(dirname \"$4\")/blender_result.txt\"\n"; }
    assert(blender::find(place) != place / "blender");  // not a program yet
    fs::permissions(place / "blender", fs::perms::owner_all);
    assert(blender::find(place) == place / "blender" && blender::find(place / "blender") == place / "blender");
    assert(blender::open(place / "blender", folder, &why));
    std::string said;
    for (int i = 0; i < 300 && said.empty(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds{10});
        said = blender::result(folder);
    }
    assert(said == "started");
#endif
    fs::remove_all(folder, error);
}

}  // namespace

// A motion inside the robot's motion archive leads to that archive and to the
// model that moves by it (file_links.h).
void test_nested_links() {
    const auto bytes = robot();
    auto opened = dmcresource::spider::actions::open_resource("robot.pac", reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size());
    const auto motions = dmcresource::open_session_child(opened.session.get(), 2);
    assert(motions && motions->children.size() == 2);
    const auto motion = dmcresource::open_session_child(motions.get(), 1);
    const auto with = dmcresource::file_links::related(motion.get());
    assert(with.size() == 2 && with[0].words == "the archive it lies in" && with[1].words == "moves by these motions");
    dmcresource::file_links::hold(*motion);
    std::string title;
    const auto model = dmcresource::file_links::open(with[1].file, &title);
    assert(model && model->renderable && title.find("MOD") != std::string::npos);
    // And back to that very motion.
    const auto back = dmcresource::file_links::related(model.get());
    assert(back.size() == 2 && back[0].words == "its motions" && dmcresource::file_links::open(back[0].file, &title));
}

int main() {
    test_nested_links();
    test_png();
    test_start(test_model());
    std::puts("blender ok");
}
