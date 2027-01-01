// The desktop shell over the C API (capi/include/dmc_reader.h), shared by
// Linux and Windows. It follows the macOS shell (apple/Sources): the core
// decides what a file is, what its menus say and how it is drawn; this file
// reads files, lays out windows and stores the user's choices.
#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "dmcresource/view_renderer.h"
#include "../capi/include/dmc_reader.h"
#include "canvas.h"
#include "dmcresource/spider/camera_files.h"
#include "host.h"
#include "painter.h"

namespace dmc_desktop {

struct SessionCloser {
    void operator()(dmc_session* session) const noexcept { dmc_close(session); }
};
// Shared: a parent stays open while the way back or the file list needs it.
using Session = std::shared_ptr<dmc_session>;
inline Session adopt(dmc_session* session) { return session ? Session{session, SessionCloser{}} : Session{}; }

struct MenuRow {
    int id{};
    std::string label, icon;
    bool ready{}, warn{};
};

struct ScriptButton {
    int script{};
    std::string label, description;
};

struct MotionCard {
    std::string name, kind, stem, description;
    int library{-1}, staged{-1};
    bool separator{};
    std::vector<ScriptButton> scripts;
};

struct KitItem {
    std::string title, label, file;
    bool dt{}, on{};
    fs::path path;  // empty: not beside the opened file
};

struct SourceFile {
    std::string name;
    std::vector<std::uint8_t> bytes;
};

struct RgbaPicture {
    int width{}, height{};
    std::vector<std::uint8_t> rgba;
};

// One line of the side panel.
struct Row {
    enum class Kind { Action, Heading, Note, Picture, Code } kind{Kind::Action};
    std::string label, detail;
    std::function<void()> run;     // a click on the row
    std::function<void()> remove;  // its x
    bool checked{}, enabled{true};
    std::uint32_t colour{};        // 0: the default
    std::shared_ptr<RgbaPicture> picture;
};

struct Panel {
    std::string title;
    std::function<std::vector<Row>()> build;
    int scroll{};
    std::shared_ptr<std::string> typed{};  // letters go here instead of to the shortcuts
};

class App {
public:
    App(Host& host, int width, int height);
    ~App();
    App(const App&) = delete;
    App& operator=(const App&) = delete;

    // Called by the host.
    void resized(int width, int height);
    void key_down(int key, bool control);
    void key_up(int key);
    void mouse_down(MouseButton button, int x, int y, bool shift, bool control);
    void mouse_up(MouseButton button, int x, int y);
    void mouse_moved(int x, int y);
    void wheel(int x, int y, float steps, bool control = false);
    void dropped(const std::vector<fs::path>& paths);
    // Advances time and draws when something changed; true when it drew.
    bool tick(float seconds);

    void open(const fs::path& path);

    // For the tests: what the shell shows now.
    [[nodiscard]] const std::string& message() const noexcept { return message_; }
    [[nodiscard]] const std::string& title() const noexcept { return title_; }
    [[nodiscard]] bool has_session() const noexcept { return session_ != nullptr; }
    [[nodiscard]] std::vector<Row> panel_rows() const { return panels_.empty() ? std::vector<Row>{} : panels_.back().build(); }
    [[nodiscard]] std::string panel_title() const { return panels_.empty() ? std::string{} : panels_.back().title; }
    [[nodiscard]] const Canvas& canvas() const noexcept { return canvas_; }
    bool press(std::string_view toolbar_label);
    [[nodiscard]] std::vector<std::pair<std::string, Rect>> tool_buttons() const {
        std::vector<std::pair<std::string, Rect>> out;
        for (const ToolButton& tool : tools_) out.emplace_back(tool.button.label, tool.button.rect);
        return out;
    }
    bool choose(std::string_view row_label);
    [[nodiscard]] const dmc_view& view() const noexcept { return view_; }
    [[nodiscard]] bool playing() const noexcept { return clock_.playing; }

private:
    struct Back {
        Session session;
        std::string title;
    };
    struct Button {
        std::string label;
        Rect rect;
        bool enabled{true}, active{};
        std::function<void()> run;
    };
    struct ToolButton {
        Button button;
        int id{};
        std::string help, detail;
    };

    // Opening and navigation
    void show(Session next, std::string title);
    void push(Session next, std::string title);
    void go_back();
    void open_child(std::size_t index);
    // While a frame is drawn the session is held for it: then what it said last.
    [[nodiscard]] std::uint64_t state() const {
        if (!session_) return 0U;
        if (!painter_.busy()) state_known_ = dmc_state_flags(session_.get());
        return state_known_;
    }
    [[nodiscard]] bool has(int bit) const { return (state() >> bit & 1U) != 0U; }
    void handle(dmc_outcome& outcome, dmc_session* opened);
    void refresh_after_change();

    // Files beside the opened one, the game folder
    struct Companion {
        std::string role, file, label;
        bool start{};
        fs::path path;  // empty: not found
    };
    struct LibraryItem {
        std::string file, label;
        fs::path path;
    };
    void build_library();
    void look_beside(const fs::path& folder);
    [[nodiscard]] std::vector<Companion> companions(const std::string& name);
    [[nodiscard]] std::vector<LibraryItem> library_group(int group) const;
    [[nodiscard]] std::vector<Row> library_rows();
    void show_search();
    void show_library_group(int group, const std::string& title, int scroll);
    // A file chosen from a list: the list is one Back above it.
    void open_from(const std::filesystem::path& path, std::function<void()> list);
    [[nodiscard]] bool can_go_back() const noexcept { return !stack_.empty() || list_behind_ != nullptr; }
    void open_volume(const fs::path& path);
    void index_game_folder();
    void set_game_folder(const fs::path& folder);
    void find_common_effects();
    void find_lender_effects(const std::string& name);
    void find_stage_archives(const std::string& stage, int slot, bool effects, bool config, bool sounds);

    // Character: kit, looks, parts
    [[nodiscard]] std::vector<KitItem> kit();
    void load_kit();
    void weave(bool proposed);
    void add_archives(const std::vector<fs::path>& paths);
    bool reassemble(std::string* unreadable);
    void add_mod_parts(const std::vector<fs::path>& paths);
    void run_companion(int id);
    [[nodiscard]] dmc_shell_facts facts() const;
    void stage_files(const std::string& role);

    // Motions, sound
    void load_cards();
    void play_card(std::size_t index, int script);
    void load_motion_file(const fs::path& path);
    void motion_loaded(const std::string& report);
    void start_motion();
    void stop_motion();
    void play_cutscene_sound();
    void play_pcm(dmc_pcm& pcm);

    // Base room
    // Parts are DMC_ROOM_PART_*.
    void load_room_part(int part, const fs::path& path);
    bool load_part(int part, const fs::path& path, bool keep, std::string* missing);
    void remove_room_part(int part);
    void rooms_changed();
    void keep_spawn(int index);
    void restore_preset(bool announce);
    void next_spot();
    [[nodiscard]] int preset() const;

    // View, camera
    [[nodiscard]] dmc_view frame_view() const;
    void frame_size(int* width, int* height) const;
    [[nodiscard]] bool to_frame(int x, int y, float* fx, float* fy) const;
    void reset_view();
    void click(int x, int y);
    void hold(int x, int y);
    void toggle_fly();
    void leave_fly();
    void set_camera_option(std::size_t index, int option);
    void toggle_viewfinder();
    void save_picture();
    void take_photo(bool raw);
    void shoot();
    void photo_step(float seconds);
    void press_switch(int tool);
    [[nodiscard]] bool switched(dmcresource::RenderFlag flag) const noexcept { return (switches_ & dmcresource::render_flag(flag)) != 0U; }
    [[nodiscard]] bool has_motion() const noexcept;
    void seek_motion(float frame);
    bool save_raw(const fs::path& path, const fs::path& developed);
    void save_text(const std::string& title, const std::string& text);
    void reset_saved();
    void load_camera_choices();
    void toggle_recording(bool ask = true);
    fs::path free_picture_path(const std::string& name);
    void record_frame();
    void show_card(int marker);
    // The next hitboxes / the body collision, by the core's step.
    void hitbox_step(char* (*step)(dmc_session*, int*));
    [[nodiscard]] int hitbox_view() const;
    void build_tools();
    void run_tool(int id);
    void show_tool_detail(int id);
    void show_collision_report(bool attack);
    void open_uv_maps();
    void play_file_sound(int id);
    void stop_sound();
    [[nodiscard]] bool sound_on() const noexcept { return sound_ && sound_->load(); }
    [[nodiscard]] bool shadows_shown() const noexcept { return shadows_.value_or(applied_.shadows); }
    void show_roles(std::uint32_t roles, int attack);
    void hide_collision();

    // Settings
    void load_store();
    void save_store();
    void apply_settings();
    [[nodiscard]] std::string stored(const std::string& key, const std::string& fallback = {}) const;
    void store(const std::string& key, const std::string& value);

    // Panels
    void show_panel(std::string title, std::function<std::vector<Row>()> build);
    void toggle_panel(const std::string& title, std::function<std::vector<Row>()> build);
    void show_phone();
    void show_bytes();
    void phone_step();
    void open_shared(const std::string& name);
    void open_in_blender();
    void start_blender();
    void show_blender(const fs::path& model);
    void look_around(float seconds);
    void show_text(std::string title, std::string text, std::vector<Row> actions = {});
    std::vector<Row> model_rows();
    std::vector<Row> scene_rows();
    std::vector<Row> inspect_rows();
    std::vector<Row> camera_rows();
    std::vector<Row> texture_rows();
    std::vector<Row> settings_rows();
    std::vector<Row> camera_setting_rows();
    std::vector<Row> info_rows();
    std::vector<Row> part_rows();
    std::vector<Row> room_rows();
    void choose_files(const std::string& title, bool many, std::function<void(const std::vector<fs::path>&)> done);
    void choose_save(const std::string& name, std::function<void(const fs::path&)> done);
    void choose_folder(const std::string& title, std::function<void(const fs::path&)> done);
    void browse(const std::string& title, fs::path folder, bool folders_only,
                std::function<void(const std::vector<fs::path>&)> done);

    // Drawing
    void layout();
    // `whole`: everything; else the view, its motion line and the message over it.
    void draw(bool whole);
    void draw_message();
    void draw_view();
    void draw_overlays();
    void draw_panel();
    void draw_strip();
    void draw_tools();
    void draw_files();
    void say(std::string text);

    Host& host_;
    Canvas canvas_;
    std::vector<Button> toolbar_;
    Rect view_rect_{}, panel_rect_{}, files_rect_{}, strip_rect_{}, tools_rect_{};
    std::vector<ToolButton> tools_;
    int tool_rows_{1}, tool_rows_laid_{1};
    std::shared_ptr<std::atomic<bool>> sound_;  // true while a sound of a file plays
    bool sound_drawn_{};
    std::optional<bool> shadows_;  // this file's own choice over Settings
    int hover_x_{-1}, hover_y_{-1};
    bool dirty_{true}, frame_dirty_{true};
    std::string message_;
    float message_left_{};

    Session session_;
    std::string title_;
    std::string about_;  // what the file is, in plain words
    std::vector<Back> stack_;
    Session list_owner_;
    int selected_child_{-1}, files_scroll_{};
    std::vector<std::string> children_;
    std::map<std::size_t, std::shared_ptr<RgbaPicture>> thumbnails_;
    std::optional<RgbaPicture> picture_;  // a texture session's own picture
    dmc_picture_view picture_view_{};     // how it is enlarged
    std::chrono::steady_clock::time_point picture_clicked_{};
    void picture_size(float size[4]) const;
    int health_{};
    std::string health_report_;

    std::optional<SourceFile> source_;
    int opened_as_{};  // dmc_opened_as of the file on disk
    fs::path source_path_;
    // What is put on around the character: the core's (dmc_weave_*); here only the files' bytes, by handle.
    struct WeaveFree { void operator()(dmc_weave* weave) const { dmc_weave_free(weave); } };
    std::unique_ptr<dmc_weave, WeaveFree> weave_{dmc_weave_new()};
    std::map<std::string, SourceFile> worn_;
    std::vector<std::string> variants_;
    std::vector<std::pair<std::string, std::string>> staged_;
    std::vector<fs::path> staged_motions_;

    dmc_view view_{};
    RgbaPicture frame_;
    Painter painter_;  // draws it, where the window lets it
    void ask_frame();
    bool draw_here_{};        // this time the window waits for the frame
    bool half_drawn_{};       // the window was drawn without asking the session
    Rect view_drawn_{};
    std::string panel_known_;
    std::vector<Row> panel_known_rows_;
    bool frame_wanted_{};     // something changed while the last one was drawn
    float painted_seconds_{}; // what the clocks did not get meanwhile
    mutable std::uint64_t state_known_{};
    int frame_result_{};
    std::vector<MotionCard> cards_;
    int active_card_{-1}, strip_scroll_{};
    dmc_playback clock_ = dmc_playback_bind(nullptr);  // the motion's; view_.motion_frame shows its frame
    dmc_spin spin_{};
    bool spinning_{};

    std::uint32_t switches_{};  // wireframe, bones, bounds, normals, stage collision: render flags
    bool broken_{};
    std::optional<std::uint32_t> roles_;
    int attack_{-1};
    std::vector<int> attacks_;

    std::string room_name_, common_effects_;
    bool room_shown_{true}, files_shown_{true};
    fs::path common_folder_, game_folder_, near_folder_;
    std::vector<fs::path> game_files_;
    struct LibraryFree { void operator()(dmc_library* library) const { dmc_library_free(library); } };
    std::unique_ptr<dmc_library, LibraryFree> library_;
    struct RoomsFree { void operator()(dmc_base_rooms* rooms) const { dmc_base_rooms_free(rooms); } };
    std::unique_ptr<dmc_base_rooms, RoomsFree> rooms_;

    bool flying_{};
    std::set<int> held_;
    std::vector<int> camera_choices_;
    bool recording_{};
    std::unique_ptr<dmcresource::spider::JpegFilm> video_;
    struct FilmSoundFree { void operator()(dmc_film_sound* sound) const { dmc_film_sound_free(sound); } };
    std::unique_ptr<dmc_film_sound, FilmSoundFree> film_sound_;
    // A picture under way: the self-timer, then the shots of a burst.
    struct Photo { fs::path path; dmc_picture_run run{}; };
    std::optional<Photo> photo_;
    int video_width_{}, video_height_{}, video_fps_{60}, video_frames_{}, video_limit_{};

    struct Drag {
        bool down{}, moved{}, held{};
        MouseButton button{MouseButton::Left};
        bool pan{}, twist{};
        int start_x{}, start_y{}, x{}, y{};
        float seconds{}, since_sample{};
        float velocity_x{}, velocity_y{};
        int sample_x{}, sample_y{};
    } drag_;

    std::shared_ptr<RgbaPicture> phone_code_;
    int phone_state_{};
    double phone_clock_{};
    bool phone_on_{}, phone_flying_{};
    float look_around_{};
    std::string blender_said_, blender_state_;
    fs::path blender_folder_;
    bool blender_waits_{};

    std::vector<Panel> panels_;
    std::vector<std::pair<Rect, Row>> shown_rows_;
    Rect panel_close_{}, panel_back_{};
    std::function<void()> list_behind_;
    std::string search_words_;
    int search_scroll_{};
    std::vector<std::pair<Rect, std::size_t>> shown_files_, shown_cards_;
    std::vector<std::pair<Rect, int>> shown_scripts_, shown_dials_;

    std::map<std::string, std::string> store_;
    dmc_applied_settings applied_{};
};

}  // namespace dmc_desktop
