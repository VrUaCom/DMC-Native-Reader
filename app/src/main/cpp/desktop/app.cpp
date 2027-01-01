#include "app_internal.h"

namespace dmc_desktop {

// ---- Life ------------------------------------------------------------------

App::App(Host& host, int width, int height) : host_{host} {
    dmc_view_reset(&view_);
    view_.motion_frame = std::numeric_limits<float>::quiet_NaN();
    load_store();
    dmc_volume_cache(utf8(host_.data_dir() / "volumes").c_str());
    room_shown_ = stored("room.shown", "1") == "1";
    files_shown_ = stored("files.shown", "1") == "1";

    // A crash of the last run: its note is shown, and the file it closed on
    // opens as its description next time.
    std::error_code error;
    const fs::path note_path = host_.data_dir() / "crash_native.txt";
    std::string report;
    if (const std::string file = stored("crash.opening"); !file.empty()) {
        report = "The reader closed while opening " + file + ".";
        store("crash.closed_on", file);
        store("crash.opening", "");
    }
    if (const auto bytes = read_file(note_path); bytes && !bytes->empty()) {
        report += (report.empty() ? "" : "\n\n") + std::string{bytes->begin(), bytes->end()};
        fs::remove(note_path, error);
    }
    dmc_crash_install(utf8(note_path).c_str());

    apply_settings();
    load_camera_choices();
    canvas_.resize(width, height);
    layout();
    if (const std::string folder = stored("game.folder"); !folder.empty()) {
        game_folder_ = from_utf8(folder);
        index_game_folder();
        find_common_effects();
    }
    rooms_.reset(dmc_base_rooms_new(stored("base.rooms").c_str()));
    restore_preset(false);
    if (!report.empty()) show_text("The last run closed", report);
    host_.set_title("DMC Native Reader");
}

void App::load_camera_choices() {
    camera_choices_.clear();
    if (dmc_camera_settings* list = dmc_camera_settings_list()) {
        for (std::size_t i = 0; i < dmc_camera_settings_count(list); ++i) {
            const dmc_camera_setting* s = dmc_camera_settings_at(list, i);
            const int kept = std::atoi(stored(std::string{"camera."} + s->id, std::to_string(s->start)).c_str());
            camera_choices_.push_back(kept >= 0 && static_cast<std::size_t>(kept) < s->option_count ? kept : s->start);
        }
        dmc_camera_settings_free(list);
        dmc_camera_set_choices(camera_choices_.data(), camera_choices_.size());
    }
}

App::~App() {
    painter_.finish();
    stop_sound();
    if (recording_) toggle_recording();
    leave_fly();
    dmc_camera_reset();
    store("crash.opening", "");
    dmc_room_clear();
    for (const int slot : {0, 1}) {
        dmc_room_effects_clear(slot);
        dmc_stage_config_clear(slot);
        dmc_room_sounds_clear(slot);
    }
    dmc_common_effects_clear();
}

void App::say(std::string text) {
    message_ = std::move(text);
    message_left_ = message_.empty() ? 0.0F : std::clamp(static_cast<float>(message_.size()) / 14.0F, 4.0F, 14.0F);
    dirty_ = true;
}

// ---- Settings ----------------------------------------------------------------

void App::load_store() {
    std::ifstream in(host_.config_dir() / "settings.txt", std::ios::binary);
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (const auto eq = line.find('='); eq != std::string::npos && eq > 0) store_[line.substr(0, eq)] = line.substr(eq + 1);
    }
}

void App::save_store() {
    std::error_code error;
    fs::create_directories(host_.config_dir(), error);
    // Written beside and renamed, so a crash never leaves half a file.
    const fs::path path = host_.config_dir() / "settings.txt", next = host_.config_dir() / "settings.new";
    {
        std::ofstream out(next, std::ios::binary | std::ios::trunc);
        for (const auto& [key, value] : store_) out << key << '=' << value << '\n';
        if (!out.flush()) return;
    }
    fs::rename(next, path, error);
}

// A value of several lines is one line of the file.
constexpr char kLineEnd = '\x1e';

std::string App::stored(const std::string& key, const std::string& fallback) const {
    const auto at = store_.find(key);
    if (at == store_.end()) return fallback;
    std::string value = at->second;
    std::ranges::replace(value, kLineEnd, '\n');
    return value;
}

void App::store(const std::string& key, const std::string& value) {
    std::string clean = value;
    std::erase(clean, '\r');
    std::ranges::replace(clean, '\n', kLineEnd);
    if (const auto at = store_.find(key); at != store_.end() && at->second == clean) return;
    if (clean.empty() && store_.find(key) == store_.end()) return;
    store_[key] = clean;
    save_store();
}

void App::apply_settings() {
    std::vector<std::string> keys;
    std::vector<float> values;
    for (const auto& [key, value] : store_)
        if (key.starts_with("view.")) {
            keys.push_back(key.substr(5));
            values.push_back(std::strtof(value.c_str(), nullptr));
        }
    std::vector<const char*> pointers;
    for (const auto& key : keys) pointers.push_back(key.c_str());
    applied_ = dmc_apply_settings(pointers.data(), values.data(), keys.size());
    frame_dirty_ = dirty_ = true;
}

// ---- Opening -----------------------------------------------------------------

void App::open(const fs::path& path) {
    const std::string name = utf8(path.filename());
    if (dmc_volume_is(name.c_str())) return open_volume(path);
    if (char* why = dmc_volume_fetch(utf8(path).c_str())) return say(take(why));
    auto source = read_source(path);
    if (!source) return say("Could not read " + name + ".");
    say("");  // what was said about the file before
    store("crash.opening", name);
    dmc_crash_context(("opening " + name).c_str());
    const bool describe = stored("crash.closed_on") == name;
    if (describe) store("crash.closed_on", "");
    dmc_open_result result = describe ? dmc_open_description(name.c_str(), source->bytes.data(), source->bytes.size())
                                      : dmc_open(name.c_str(), source->bytes.data(), source->bytes.size());
    store("crash.opening", "");
    std::string title = take(result.title);
    if (result.session == nullptr) {
        dmc_crash_context("idle");
        return say(title.empty() ? name + " is not a file the Reader reads." : title);
    }
    dmc_crash_context(("viewing " + name).c_str());

    stack_.clear();
    list_owner_.reset();
    panels_.clear();
    source_ = std::move(*source);
    source_path_ = path;
    opened_as_ = result.opened_as;
    const bool character = result.opened_as == DMC_OPENED_ASSEMBLED_PAC;
    dmc_weave_open(weave_.get(), character ? name.c_str() : "", utf8(path).c_str());
    worn_.clear();
    variants_ = character ? take_strings(dmc_variant_names(name.c_str()))
                                                             : std::vector<std::string>{};
    staged_.clear();
    staged_motions_.clear();
    dmc_room_effects_clear(1);
    dmc_stage_config_clear(1);
    dmc_room_sounds_clear(1);
    // A volume's file opened any other way still has the volume's list behind it.
    list_behind_ = nullptr;
    if (dmc_volume_is_inside(utf8(path).c_str())) list_behind_ = [this] { show_search(); };
    show(adopt(result.session), title.empty() ? name : title);
    look_beside(path.parent_path());
    load_kit();
    find_common_effects();
    find_lender_effects(name);
    if (result.opened_as == DMC_OPENED_STAGE) {
        find_stage_archives(name, 1, true, true, true);
        reset_view();
    }
    if (describe) say(name + " closed the Reader last time: shown as its description.");
}

void App::show(Session next, std::string title) {
    stop_motion();
    if (recording_) toggle_recording();
    leave_fly();
    spinning_ = false;
    held_.clear();
    painter_.finish();
    painter_.forget();
    frame_wanted_ = false;
    view_drawn_ = {};
    session_ = std::move(next);
    title_ = std::move(title);
    host_.set_title(title_ + " - DMC Native Reader");
    // What it is, in plain words, every time something opens.
    about_ = take(dmc_about_line(session_.get(), title_.c_str()));

    picture_.reset();
    picture_view_ = {};
    int width = 0, height = 0;
    if (dmc_image_preview_size(session_.get(), &width, &height) && width > 0 && height > 0) {
        RgbaPicture picture{width, height, {}};
        picture.rgba.resize(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4U);
        if (dmc_image_preview(session_.get(), picture.rgba.data(), picture.rgba.size())) picture_ = std::move(picture);
    }
    char* report = nullptr;
    health_ = dmc_file_health(session_.get(), title_.c_str(), &report);
    health_report_ = take(report);

    // An archive takes the file column; one of its files keeps the archive's.
    if (const std::size_t count = dmc_child_count(session_.get()); count > 0) {
        list_owner_ = session_;
        selected_child_ = -1;
        files_scroll_ = 0;
        children_.clear();
        thumbnails_.clear();
        for (std::size_t i = 0; i < count; ++i) children_.push_back(take(dmc_child_title(session_.get(), i)));
    } else if (selected_child_ < 0 || !list_owner_) {
        list_owner_.reset();
        children_.clear();
        thumbnails_.clear();
    }

    switches_ = 0U;
    roles_.reset();
    shadows_.reset();
    attack_ = -1;
    attacks_.clear();
    clock_ = dmc_playback_bind(nullptr);
    active_card_ = -1;
    strip_scroll_ = 0;
    load_cards();
    reset_view();
    view_.motion_frame = std::numeric_limits<float>::quiet_NaN();
    frame_ = {};
    frame_result_ = 0;
    for (Panel& panel : panels_) panel.scroll = 0;
    layout();
    frame_dirty_ = dirty_ = true;
}

void App::push(Session next, std::string title) {
    if (session_) stack_.push_back({session_, title_});
    selected_child_ = -1;
    show(std::move(next), std::move(title));
}

void App::go_back() {
    if (stack_.empty()) {
        if (const auto list = list_behind_) {
            panels_.clear();
            list();
        }
        return;
    }
    Back back = std::move(stack_.back());
    stack_.pop_back();
    selected_child_ = -1;
    show(std::move(back.session), std::move(back.title));
}

void App::open_child(std::size_t index) {
    const Session owner = list_owner_ ? list_owner_ : session_;
    if (!owner || index >= dmc_child_count(owner.get())) return;
    Session child = adopt(dmc_open_child(owner.get(), index));
    if (!child) return say("This file could not be opened.");
    // Back returns to the archive, not through every file looked at.
    if (session_ == owner) stack_.push_back({owner, title_});
    selected_child_ = static_cast<int>(index);
    show(std::move(child), take(dmc_child_title(owner.get(), index)));
}

void App::handle(dmc_outcome& outcome, dmc_session* opened) {
    const std::string text = copy(outcome.message), title = copy(outcome.title);
    const int step = outcome.step, marker = outcome.marker;
    dmc_outcome_free(&outcome);
    if (opened != nullptr) {
        push(adopt(opened), title.empty() ? title_ : title);
        if (!text.empty()) say(text);
        return;
    }
    if (!text.empty()) say(text);
    switch (step) {
        case DMC_STEP_SHOW_MARKER_CARD: show_card(marker); break;
        case DMC_STEP_RESET_VIEW: reset_view(); break;
        case DMC_STEP_LEAVE_FLY: if (flying_) toggle_fly(); break;
        case DMC_STEP_PICK_STAGE_CONFIG:
            choose_files("Stage configuration (stNNNcfg.pac)", false, [this](const auto& paths) {
                const auto file = read_source(paths.front());
                if (!file) return say("Could not read the file.");
                const int slot = session_ ? dmc_stage_slot(session_.get()) : 0;
                if (slot == 0) return load_room_part(DMC_ROOM_PART_CONFIG, paths.front());
                dmc_outcome loaded = dmc_stage_config_load(file->name.c_str(), file->bytes.data(), file->bytes.size(), slot);
                handle(loaded, nullptr);
                refresh_after_change();
            });
            break;
        case DMC_STEP_PICK_CUTSCENE_SOUND:
            choose_files("The cutscene's sound (.ogg)", false, [this](const auto& paths) {
                const auto file = read_source(paths.front());
                if (!file || !session_) return say("Could not read the file.");
                dmc_outcome loaded = dmc_cutscene_sound_load(session_.get(), file->name.c_str(), file->bytes.data(), file->bytes.size());
                handle(loaded, nullptr);
                // The new sound joins the cutscene where it stands.
                const dmc_playback was = clock_;
                clock_ = dmc_playback_bind(session_.get());
                dmc_playback_seek(&clock_, was.frame);
                if (was.playing) start_motion();
            });
            break;
        default: break;
    }
    frame_dirty_ = dirty_ = true;
}

void App::refresh_after_change() {
    layout();
    frame_dirty_ = dirty_ = true;
}

// ---- Files beside the opened one, the game folder -----------------------------

// One folder of the library: its files, and what is below it.
static void walk(const fs::path& root, int depth, std::vector<fs::path>* out) {
    std::error_code error;
    std::vector<fs::path> folders;
    for (fs::directory_iterator at{root, fs::directory_options::skip_permission_denied, error}, end; !error && at != end; at.increment(error)) {
        std::error_code ignored;
        if (at->is_directory(ignored)) folders.push_back(at->path());
        else out->push_back(at->path());
    }
    if (depth > 0)
        for (const fs::path& folder : folders) walk(folder, depth - 1, out);
}

// The files beside the opened one, then those of the game folder.
void App::build_library() {
    library_.reset(dmc_library_new());
    std::vector<fs::path> files;
    if (!near_folder_.empty()) walk(near_folder_, 0, &files);
    files.insert(files.end(), game_files_.begin(), game_files_.end());
    for (const fs::path& file : files)
        if (!dmc_library_add(library_.get(), utf8(file.filename()).c_str(), utf8(file.parent_path()).c_str(), utf8(file).c_str())) break;
}

// A volume opened by itself: its folder is where files are looked for, and the list of them all opens.
void App::open_volume(const fs::path& path) {
    look_beside(path.parent_path());
    const std::string name = utf8(path.filename());
    for (const std::string& line : take_strings(dmc_library_volumes(library_.get())))
        if (const auto field = split_tabs(line, 2); field.size() == 2 && field[0] == name) say(field[0] + ": " + field[1]);
    if (dmc_library_count(library_.get()) == 0) return say("Could not read " + name + ".");
    panels_.clear();
    search_words_.clear();
    search_scroll_ = 0;
    show_search();
}

void App::open_from(const fs::path& path, std::function<void()> list) {
    open(path);
    list_behind_ = std::move(list);
    layout();
}

void App::look_beside(const fs::path& given) {
    // Beside a volume's file is where the volume is.
    const std::string home = take(dmc_volume_home(utf8(given).c_str()));
    const fs::path folder = home.empty() ? given : from_utf8(home);
    if (library_ && folder == near_folder_) return;
    near_folder_ = folder;
    build_library();
}

std::vector<App::Companion> App::companions(const std::string& name) {
    std::vector<Companion> out;
    for (const std::string& line : take_strings(dmc_library_companions(library_.get(), name.c_str(), utf8(near_folder_).c_str()))) {
        const auto field = split_tabs(line, 5);
        if (field.size() == 5) out.push_back({field[0], field[1], field[2], field[3] == "1", from_utf8(field[4])});
    }
    return out;
}

std::vector<App::LibraryItem> App::library_group(int group) const {
    std::vector<LibraryItem> out;
    for (const std::string& line : take_strings(dmc_library_group(library_.get(), group))) {
        const auto field = split_tabs(line, 3);
        if (field.size() == 3) out.push_back({field[0], field[1], from_utf8(field[2])});
    }
    return out;
}

void App::index_game_folder() {
    game_files_.clear();
    if (!game_folder_.empty()) {
        walk(game_folder_, DMC_LIBRARY_MAX_DEPTH, &game_files_);
        if (game_files_.empty()) say("The game folder " + utf8(game_folder_) + " has no files the Reader can read.");
    }
    build_library();
}

void App::set_game_folder(const fs::path& folder) {
    game_folder_ = folder;
    store("game.folder", utf8(folder));
    index_game_folder();
    if (common_effects_.empty()) find_common_effects();
    dirty_ = true;
}

// The game's common effect bank, once per folder of the files opened.
void App::find_common_effects() {
    if (!common_effects_.empty() && common_folder_ == near_folder_) return;
    fs::path file;
    if (char* handle = dmc_library_find(library_.get(), "static_effect.pac", utf8(near_folder_).c_str())) file = from_utf8(take(handle));
    if (file.empty() || (!common_effects_.empty() && file.parent_path() != near_folder_)) return;
    const auto bytes = read_file(file);
    if (!bytes) return;
    const std::string name = utf8(file.filename());
    if (char* detail = dmc_common_effects_load(name.c_str(), bytes->data(), bytes->size())) {
        dmc_string_free(detail);
        common_effects_ = name;
        common_folder_ = file.parent_path();
        refresh_after_change();
    }
}

// Another enemy's archive this one takes effects from, when it is at hand.
void App::find_lender_effects(const std::string& name) {
    for (const Companion& item : companions(name)) {
        if (item.role != "lender" || item.path.empty()) continue;
        const auto bytes = read_file(item.path);
        if (!bytes) continue;
        if (char* detail = dmc_lender_effects_load(item.file.c_str(), bytes->data(), bytes->size())) {
            dmc_string_free(detail);
            refresh_after_change();
        }
    }
}

void App::find_stage_archives(const std::string& stage, int slot, bool effects, bool config, bool sounds) {
    std::string found, missing;
    bool any = false;
    for (const Companion& item : companions(stage)) {
        const bool effect = item.role == "effects", settings = item.role == "config", sound = item.role == "sounds";
        if (!((effect && effects) || (settings && config) || (sound && sounds))) continue;
        any = true;
        const auto bytes = item.path.empty() ? std::nullopt : read_file(item.path);
        bool ok = false;
        if (bytes && settings) {
            dmc_outcome outcome = dmc_stage_config_load(item.file.c_str(), bytes->data(), bytes->size(), slot);
            ok = outcome.ok;
            dmc_outcome_free(&outcome);
        } else if (bytes) {
            char* detail = effect ? dmc_room_effects_load(item.file.c_str(), bytes->data(), bytes->size(), slot)
                                  : dmc_room_sounds_load(item.file.c_str(), bytes->data(), bytes->size(), slot);
            ok = detail != nullptr;
            dmc_string_free(detail);
        }
        std::string& list = ok ? found : missing;
        list += (list.empty() ? "" : ", ") + item.file;
    }
    if (!any) return;
    std::string text = message_;
    if (!found.empty()) text += (text.empty() ? "" : "\n") + std::string{"Loaded with it: "} + found;
    if (!missing.empty())
        text += (text.empty() ? "" : "\n") + std::string{"Not beside it"} +
                (game_folder_.empty() ? " (Settings: Game folder finds them anywhere): " : " nor in the game folder: ") + missing;
    say(text);
    refresh_after_change();
}

// ---- Character: kit, looks, parts -----------------------------------------------

// The kit's rows, what is on and every step are the core's (dmc_weave_*).
std::vector<KitItem> App::kit() {
    std::vector<KitItem> out;
    if (!source_ || library_ == nullptr) return out;
    for (const std::string& line : take_strings(dmc_weave_offer(weave_.get(), library_.get(), utf8(near_folder_).c_str())))
        if (const auto f = split_tabs(line, 7); f.size() == 7)
            out.push_back({f[0], f[1], f[2], f[4] == "1", f[5] == "1", from_utf8(f[6])});
    return out;
}

void App::load_kit() {
    if (!kit().empty()) weave(dmc_weave_start(weave_.get()));
}

void App::add_archives(const std::vector<fs::path>& paths) {
    bool proposed = false;
    for (const fs::path& path : paths) proposed = dmc_weave_add(weave_.get(), utf8(path.filename()).c_str(), utf8(path).c_str());
    weave(proposed);
}

// The set the core proposed becomes the scene, or everything stays as it was.
void App::weave(bool proposed) {
    if (proposed) {
        std::string unreadable;
        if (reassemble(&unreadable)) dmc_weave_settle(weave_.get());
        else dmc_weave_refuse(weave_.get(), unreadable.c_str());
    }
    if (const std::string line = take(dmc_weave_says(weave_.get())); !line.empty()) say(line);
}

bool App::reassemble(std::string* unreadable) {
    std::vector<Session> sessions;
    std::vector<const dmc_session*> handles;
    std::vector<std::string> names;
    std::map<std::string, SourceFile> worn;
    for (const std::string& line : take_strings(dmc_weave_pacs(weave_.get()))) {
        const auto pac = split_tabs(line, 2);
        if (pac.size() != 2) return false;
        const std::string& handle = pac[1];
        *unreadable = pac[0];
        const SourceFile* file = source_ && handle == utf8(source_path_) ? &*source_ : nullptr;
        if (file == nullptr) {
            if (const auto known = worn_.find(handle); known != worn_.end()) worn.insert(*known);
            else if (auto read = read_source(from_utf8(handle))) worn.emplace(handle, std::move(*read));
            else return false;
            file = &worn.at(handle);
        }
        Session one = adopt(dmc_open_source(file->name.c_str(), file->bytes.data(), file->bytes.size()));
        if (!one) return false;
        handles.push_back(one.get());
        sessions.push_back(std::move(one));
        names.push_back(pac[0]);
    }
    unreadable->clear();
    std::vector<const char*> texts;
    for (const std::string& name : names) texts.push_back(name.c_str());
    Session scene = adopt(dmc_assemble(handles.data(), texts.data(), handles.size(), static_cast<std::size_t>(dmc_weave_look_now(weave_.get()))));
    if (!scene) return false;
    const dmc_view kept = view_;
    stack_.clear();
    selected_child_ = -1;
    show(std::move(scene), take(dmc_weave_title(weave_.get())));
    view_.yaw = kept.yaw;
    view_.pitch = kept.pitch;
    view_.zoom = kept.zoom;
    worn_ = std::move(worn);
    return true;
}

// The open model grows: its parts keep their textures and places, and Back shows it as it was.
void App::add_mod_parts(const std::vector<fs::path>& paths) {
    if (!session_) return say("Open a MOD first.");
    std::vector<Session> sessions;
    std::vector<const dmc_session*> handles;
    std::vector<std::string> names;
    for (const fs::path& path : paths) {
        const auto file = read_source(path);
        Session one = file ? adopt(dmc_open_source(file->name.c_str(), file->bytes.data(), file->bytes.size())) : Session{};
        if (!one) return say(utf8(path.filename()) + " is not a model the Reader reads.");
        handles.push_back(one.get());
        names.push_back(file->name);
        sessions.push_back(std::move(one));
    }
    std::vector<const char*> texts;
    for (const std::string& name : names) texts.push_back(name.c_str());
    char* title = nullptr;
    Session model = adopt(dmc_add_models(session_.get(), title_.c_str(), handles.data(), texts.data(), handles.size(), &title));
    const std::string shown = take(title);
    if (!model) return say("Only MOD models can be put together.");
    push(std::move(model), shown);
    show_panel("Parts", [this] { return part_rows(); });
}

void App::stage_files(const std::string& role) {
    choose_files(role + " files for this model", true, [this, role](const auto& paths) {
        for (const fs::path& path : paths) {
            staged_.emplace_back(role, utf8(path.filename()));
            if (role == "Motion") staged_motions_.push_back(path);
        }
        load_cards();
        layout();
        say(std::to_string(paths.size()) + " " + lower(role) + " file(s) staged: see Info.");
    });
}

void App::run_companion(int id) {
    if (!session_ && id != kOpenFile && id != kGestures) return;
    const auto browse_source = [this] {
        Session raw = source_ ? adopt(dmc_open_source(source_->name.c_str(), source_->bytes.data(), source_->bytes.size())) : Session{};
        if (!raw) return say("The archive's files are not available.");
        push(std::move(raw), source_->name);
    };
    switch (id) {
        case kOpenFile: return choose_files("Open a game file", false, [this](const auto& p) { open(p.front()); });
        case kRoom: return choose_files("Base room (stNNN.pac)", false, [this](const auto& p) { load_room_part(DMC_ROOM_PART_ROOM, p.front()); });
        case kSounds: {
            const int slot = dmc_stage_slot(session_.get());
            return choose_files("Stage sounds (snd_rNNN.pac)", false, [this, slot](const auto& p) {
                if (slot == 0) return load_room_part(DMC_ROOM_PART_SOUNDS, p.front());
                const auto file = read_source(p.front());
                const std::string detail = file ? take(dmc_room_sounds_load(file->name.c_str(), file->bytes.data(), file->bytes.size(), slot)) : "";
                say(detail.empty() ? "No sounds the Reader can play." : detail);
            });
        }
        case kTextureFormat: {
            const auto names = take_strings(dmc_texture_format_names()), labels = take_strings(dmc_texture_format_labels());
            return show_panel("Texture format", [this, names, labels] {
                std::vector<Row> rows{note("A new copy opens with its textures re-encoded; Save file writes it. The original stays as it is.")};
                for (std::size_t i = 0; i < names.size() && i < labels.size(); ++i)
                    rows.push_back(action(labels[i], [this, name = names[i]] {
                        char* detail = nullptr;
                        Session made = adopt(dmc_reencode_textures(session_.get(), name.c_str(), false, &detail));
                        const std::string text = take(detail);
                        if (!made) return say("Format change failed: " + text);
                        push(std::move(made), title_ + " \xC2\xB7 " + name);
                        say(split_line(text).first);
                    }));
                return rows;
            });
        }
        case kSaveFile: {
            const char* name = nullptr;
            const std::uint8_t* bytes = nullptr;
            std::size_t size = 0;
            if (!dmc_source(session_.get(), &name, &bytes, &size) || size == 0)
                return say("Nothing to save: only an assembled or re-encoded file is saved.");
            // Copied now: the session may change while the dialog is open.
            auto data = std::make_shared<std::vector<std::uint8_t>>(bytes, bytes + size);
            return choose_save(copy(name), [this, data](const fs::path& path) {
                std::error_code error;
                if (!source_path_.empty() && fs::equivalent(path, source_path_, error))
                    return say("That is the opened file itself: the Reader never writes over an original. Pick another name.");
                std::ofstream out(path, std::ios::binary | std::ios::trunc);
                out.write(reinterpret_cast<const char*>(data->data()), static_cast<std::streamsize>(data->size()));
                say(out.flush() ? "Saved " + utf8(path.filename()) + "." : "Could not write " + utf8(path) + ".");
            });
        }
        case kAddPac: return choose_files("PACs to add to the character", true, [this](const auto& p) { add_archives(p); });
        case kBrowseAssembledPac:
        case kBrowseStagePac: return browse_source();
        case kStageEffects:
            return choose_files("Stage effect bank (stNNN_effect.pac)", false, [this](const auto& p) {
                const auto file = read_source(p.front());
                const int slot = session_ ? dmc_stage_slot(session_.get()) : 0;
                if (slot == 0) return load_room_part(DMC_ROOM_PART_EFFECTS, p.front());
                const std::string detail = file ? take(dmc_room_effects_load(file->name.c_str(), file->bytes.data(), file->bytes.size(), slot)) : "";
                say(detail.empty() ? "No effects read." : detail);
                refresh_after_change();
            });
        case kAddModParts: return choose_files("MODs to add as parts", true, [this](const auto& p) { add_mod_parts(p); });
        case kCompositeParts:
        case kPlaceModPart:
        case kResetModPlacement: return show_panel("Parts", [this] { return part_rows(); });
        case kAttachPtx:
            return choose_files("PTX textures for the model", false, [this](const auto& p) {
                const auto file = read_source(p.front());
                const bool ok = file && dmc_attach_ptx(session_.get(), -1, file->name.c_str(), file->bytes.data(), file->bytes.size());
                say(ok ? file->name + " attached." : "The textures could not be attached: see Info.");
                refresh_after_change();
            });
        case kStageMotion: return stage_files("Motion");
        case kStageTexture: return stage_files("Texture");
        case kStagePhysics: return stage_files("Physics");
        case kStageCloth: return stage_files("Cloth");
        case kStageOther: return stage_files("Other");
        case kDiagnostics: return show_text("Diagnostics", take(dmc_diagnostics(session_.get())));
        case kPreflight: return show_text("File check", take(dmc_preflight(session_.get(), false)));
        case kCompare:
            return choose_files("The file to compare the open one with", false, [this](const auto& p) {
                const auto bytes = read_file(p.front());
                if (!bytes) return say("Could not read " + utf8(p.front().filename()));
                show_text("Comparison", take(dmc_compare(session_.get(), utf8(p.front().filename()).c_str(), bytes->data(), bytes->size())));
            });
        case kBytes: return show_bytes();
        case kPhoneCamera: return show_phone();
        case kBlender: return open_in_blender();
        case kPhoto: return take_photo(false);
        case kVideo: return toggle_recording();
        case kSettings: return show_panel("Settings", [this] { return settings_rows(); });
        case kCameraSettings: return show_panel("Photo camera", [this] { return camera_setting_rows(); });
        case kGestures:
            return show_text("Mouse and keys",
                "Left drag: turn\nRight drag, or Ctrl + left drag: twist\nMiddle drag, or Shift + left drag: pan\nWheel: zoom; Ctrl + wheel: move the camera forward or back\n"
                "Click: joint, marker, or a spot on the room's floor\nHold: the joint's or marker's card\n\n"
                "O open, Backspace back, I info, 0 reset view\nW wireframe, T bones, H hitboxes, B body collision\n"
                "Space play or pause, [ ] one frame, M next motion, C next look\nF fly (W A S D move, arrows look), N next spot\n"
                "V viewfinder, K focus lock, , . focus ring, L level, P picture\nF11 full screen, Esc close the panel");
        case kRoomToggle:
            room_shown_ = !room_shown_;
            store("room.shown", room_shown_ ? "1" : "0");
            frame_dirty_ = dirty_ = true;
            return;
        case kNextSpot: return next_spot();
        default: break;
    }
    dmc_session* opened = nullptr;
    dmc_outcome outcome = dmc_run_companion_action(session_.get(), id, &opened);
    handle(outcome, opened);
    if (opened == nullptr) {
        load_cards();
        refresh_after_change();
    }
}

// ---- Motions, sound --------------------------------------------------------------

void App::load_cards() {
    cards_.clear();
    if (!session_ || picture_) return;
    std::vector<std::string> names;
    std::vector<const char*> pointers;
    for (const fs::path& path : staged_motions_) names.push_back(utf8(path.filename()));
    for (const auto& name : names) pointers.push_back(name.c_str());
    dmc_motion_strip* strip = dmc_motion_strip_build(session_.get(), true, pointers.data(), pointers.size());
    if (strip == nullptr) return;
    for (std::size_t i = 0; i < dmc_motion_strip_count(strip); ++i) {
        const dmc_motion_card* card = dmc_motion_strip_card(strip, i);
        if (card == nullptr) continue;
        MotionCard out{copy(card->name), copy(card->kind), copy(card->stem), copy(card->description),
                       card->library_index, card->staged_index, card->separator_before, {}};
        for (std::size_t s = 0; s < card->script_count; ++s)
            out.scripts.push_back({card->scripts[s].script_index, copy(card->scripts[s].label), copy(card->scripts[s].description)});
        cards_.push_back(std::move(out));
    }
    dmc_motion_strip_free(strip);
}

void App::motion_loaded(const std::string& report) {
    clock_ = dmc_playback_bind(session_.get());
    view_.motion_frame = clock_.frame;
    if (!report.empty()) say(report);
    start_motion();
    frame_dirty_ = dirty_ = true;
}

void App::play_card(std::size_t index, int script) {
    if (!session_ || index >= cards_.size()) return;
    const MotionCard card = cards_[index];
    if (card.library < 0) {
        if (card.staged >= 0 && static_cast<std::size_t>(card.staged) < staged_motions_.size())
            load_motion_file(staged_motions_[static_cast<std::size_t>(card.staged)]);
    } else {
        const auto motion = static_cast<std::size_t>(card.library);
        motion_loaded(take(script >= 0 ? dmc_load_scripted_motion(session_.get(), static_cast<std::size_t>(script), motion)
                                       : dmc_load_library_motion(session_.get(), motion)));
    }
    active_card_ = static_cast<int>(index);
}

void App::load_motion_file(const fs::path& path) {
    const auto file = read_source(path);
    if (!file || !session_) return say("Could not read the motion.");
    const std::string report = take(dmc_load_motion(session_.get(), file->name.c_str(), file->bytes.data(), file->bytes.size()));
    load_cards();
    layout();
    motion_loaded(report);
}

void App::start_motion() {
    if (!dmc_playback_start(&clock_)) return;
    view_.motion_frame = clock_.frame;
    play_cutscene_sound();
    dirty_ = true;
}

void App::stop_motion() {
    // Also stops a sound: its source may read the session that is about to go.
    dmc_playback_stop(&clock_);
    stop_sound();
    dirty_ = true;
}

bool App::has_motion() const noexcept { return std::isfinite(clock_.frame); }

void App::seek_motion(float frame) {
    if (!has_motion()) return;
    stop_motion();
    dmc_playback_seek(&clock_, frame);
    view_.motion_frame = clock_.frame;
    frame_dirty_ = true;
}

void App::play_cutscene_sound() {
    std::uint32_t rate = 0, channels = 0;
    if (!session_ || recording_ || !dmc_cutscene_audio_format(session_.get(), &rate, &channels) || channels == 0) return;
    // The source keeps the session open until the host lets go of it.
    host_.play(rate, channels, [session = session_, channels, at = dmc_cutscene_audio_position(session_.get(), view_.motion_frame)](
                                   std::int16_t* out, std::size_t frames) mutable {
        const std::size_t got = dmc_cutscene_audio_read(session.get(), at, frames, out, frames * channels) / channels;
        at += static_cast<std::int64_t>(got);
        return got;
    });
}

void App::stop_sound() {
    host_.stop_audio();
    sound_.reset();
    dmc_film_sound_stop(film_sound_.get());
}

void App::play_file_sound(int id) {
    dmc_pcm pcm = dmc_sound_pcm(session_.get(), id);
    play_pcm(pcm);
}

void App::play_pcm(dmc_pcm& pcm) {
    const std::string text = copy(pcm.message);
    if (pcm.samples == nullptr || pcm.sample_count == 0) {
        say(text.empty() ? "This sound could not be decoded." : text);
    } else {
        dmc_film_sound_play(film_sound_.get(), pcm.samples, pcm.sample_count, pcm.sample_rate);
        const auto on = std::make_shared<std::atomic<bool>>(true);
        const bool ok = host_.play(pcm.sample_rate, 1, [data = std::vector<std::int16_t>(pcm.samples, pcm.samples + pcm.sample_count), at = std::size_t{0}, on](
                                       std::int16_t* out, std::size_t frames) mutable {
            const std::size_t count = std::min(frames, data.size() - at);
            std::copy_n(data.data() + at, count, out);
            at += count;
            if (at == data.size()) on->store(false);
            return count;
        });
        if (ok) sound_ = on; else sound_.reset();
        if (!ok) say("No sound output was found on this computer.");
        else if (!text.empty()) say(text);
    }
    dmc_pcm_free(&pcm);
}

// ---- Base room -----------------------------------------------------------------

// What is kept and loaded together is the core's (spider/base_rooms.h); the
// shell reads the files and stores the text.
int App::preset() const { return dmc_base_rooms_chosen(rooms_.get()); }

void App::rooms_changed() {
    store("base.rooms", take(dmc_base_rooms_text(rooms_.get())));
    room_name_ = take(dmc_base_room_loaded(DMC_ROOM_PART_ROOM));
    refresh_after_change();
}

bool App::load_part(int part, const fs::path& path, bool keep, std::string* missing) {
    const auto file = read_source(path);
    if (!file) {
        say("Could not read " + utf8(path.filename()) + ".");
        return false;
    }
    if (part == DMC_ROOM_PART_ROOM) look_beside(path.parent_path());
    char* message = nullptr;
    dmc_strings* next = dmc_base_rooms_load(rooms_.get(), library_.get(), part, file->name.c_str(), utf8(path).c_str(),
                                            utf8(path.parent_path()).c_str(), file->bytes.data(), file->bytes.size(), keep, &message);
    const bool ok = next != nullptr;
    std::string text = take(message), found;
    for (const std::string& line : take_strings(next)) {
        const auto step = split_tabs(line, 3);
        if (step.size() != 3) continue;
        if (!step[2].empty() && load_part(std::atoi(step[0].c_str()), from_utf8(step[2]), false, nullptr)) found += (found.empty() ? "" : ", ") + step[1];
        else if (missing != nullptr) *missing += (missing->empty() ? "" : ", ") + step[1];
    }
    if (!found.empty()) text += "\nLoaded with it: " + found;
    if (missing != nullptr && !missing->empty())
        text += std::string{"\nNot beside it"} +
                (game_folder_.empty() ? " (Settings: Game folder finds them anywhere): " : " nor in the game folder: ") + *missing;
    say(text);
    return ok;
}

void App::load_room_part(int part, const fs::path& path) {
    std::string missing;
    (void)load_part(part, path, true, &missing);
    rooms_changed();
}

// Part -1: the room and all of its archives.
void App::remove_room_part(int part) {
    if (part == DMC_ROOM_PART_SOUNDS || part < 0) stop_sound();
    dmc_base_rooms_remove(rooms_.get(), part);
    rooms_changed();
}

void App::restore_preset(bool announce) {
    const auto steps = take_strings(dmc_base_rooms_start(rooms_.get()));
    std::error_code error;
    if (steps.empty() && announce) say("Base room " + std::to_string(preset()) + " is empty: choose a room for it.");
    for (const std::string& line : steps) {
        const auto step = split_tabs(line, 3);
        if (step.size() != 3) continue;
        const fs::path path = from_utf8(step[2]);
        std::string missing;
        if (fs::is_regular_file(path, error)) (void)load_part(std::atoi(step[0].c_str()), path, false, &missing);
        else say("Base room " + std::to_string(preset()) + ": " + step[2] + " is not there any more.");
    }
    dmc_base_rooms_stand(rooms_.get());
    rooms_changed();
}

void App::keep_spawn(int index) {
    dmc_base_rooms_set_spawn(rooms_.get(), index);
    store("base.rooms", take(dmc_base_rooms_text(rooms_.get())));
}

void App::next_spot() {
    if (room_name_.empty()) return say("Load a base room first (Scene).");
    dmc_base_spot spot = dmc_next_base_spot();
    if (spot.index < 0) {
        say("The room has no spot to stand on.");
    } else {
        const std::string title = copy(spot.title);
        say((spot.spawn ? "Spawn point " : "Spot ") + std::to_string(spot.index + 1) + " of " + std::to_string(spot.count) +
            (title.empty() ? "" : ": " + title));
        keep_spawn(spot.spawn ? spot.index : -1);
    }
    dmc_base_spot_free(&spot);
    frame_dirty_ = true;
}

}  // namespace dmc_desktop
