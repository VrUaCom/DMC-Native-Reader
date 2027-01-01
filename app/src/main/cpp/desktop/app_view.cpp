// The shell's view: camera, input, panels and drawing (app.h).
#include "app_internal.h"
#include "png_io.h"

#if defined(_WIN32)
#include <cstdio>
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace dmc_desktop {

// ---- View and camera ---------------------------------------------------------

void App::frame_size(int* width, int* height) const {
    double w = std::max(1, view_rect_.w), h = std::max(1, view_rect_.h);
    const double cap = std::max(360, applied_.max_side), longest = std::max(w, h);
    if (longest > cap) {
        w *= cap / longest;
        h *= cap / longest;
    }
    *width = std::clamp(static_cast<int>(std::lround(w)), DMC_RENDER_MIN_SIDE, DMC_RENDER_MAX_SIDE);
    *height = std::clamp(static_cast<int>(std::lround(h)), DMC_RENDER_MIN_SIDE, DMC_RENDER_MAX_SIDE);
}

bool App::to_frame(int x, int y, float* fx, float* fy) const {
    if (!view_rect_.contains(x, y)) return false;
    int width = 0, height = 0;
    frame_size(&width, &height);
    *fx = (static_cast<float>(x - view_rect_.x) + 0.5F) * static_cast<float>(width) / static_cast<float>(view_rect_.w);
    *fy = (static_cast<float>(y - view_rect_.y) + 0.5F) * static_cast<float>(height) / static_cast<float>(view_rect_.h);
    return true;
}

dmc_view App::frame_view() const {
    dmc_view view = view_;
    std::uint32_t flags = applied_.render_flags;
    if (has(kBitUvMapView)) {
        flags = render_flag(RenderFlag::UvLayout);
    } else {
        if (shadows_shown()) flags |= render_flag(RenderFlag::Shadows);
        if (!room_name_.empty() && room_shown_) flags |= render_flag(RenderFlag::Room);
    }
    if (roles_) flags |= render_flag(RenderFlag::Collision);
    flags |= switches_;
    if (applied_.fast_preview && (drag_.moved || spinning_)) flags |= render_flag(RenderFlag::Preview);
    view.render_flags = flags;
    view.window = nullptr;
    return view;
}

// The orbit turns about where the flight looked; pan and dolly are spent.
void App::leave_fly() {
    if (!flying_) return;
    flying_ = false;
    held_.clear();
    if (session_) dmc_fly_leave(session_.get(), view_.yaw, view_.pitch);
    view_.pan_x = view_.pan_y = view_.dolly = 0.0F;
}

void App::reset_view() {
    leave_fly();
    // The core keeps the point a flight ended at until it is told: without
    // this the next file would be seen from there.
    dmc_camera_reset();
    dmc_view_reset(&view_);
    view_.pan_x = view_.pan_y = view_.room_yaw = view_.dolly = 0.0F;
    float start[3]{};
    if (session_ && dmc_stage_start_view(session_.get(), start)) {
        view_.yaw = start[0];
        view_.pitch = start[1];
        view_.zoom = start[2];
    }
    spinning_ = false;
    frame_dirty_ = dirty_ = true;
}

void App::picture_size(float size[4]) const {
    size[0] = static_cast<float>(view_rect_.w);
    size[1] = static_cast<float>(view_rect_.h);
    size[2] = picture_ ? static_cast<float>(picture_->width) : 0.0F;
    size[3] = picture_ ? static_cast<float>(picture_->height) : 0.0F;
}

void App::click(int x, int y) {
    if (picture_) {
        // Two clicks: the picture fills the view there, or is whole again.
        const auto now = std::chrono::steady_clock::now();
        const bool second = now - picture_clicked_ < std::chrono::milliseconds(400);
        picture_clicked_ = second ? std::chrono::steady_clock::time_point{} : now;
        float size[4];
        picture_size(size);
        if (second) dirty_ |= dmc_picture_toggle(&picture_view_, static_cast<float>(x - view_rect_.x), static_cast<float>(y - view_rect_.y), size);
        return;
    }
    float fx = 0, fy = 0;
    if (!session_ || picture_ || !to_frame(x, y, &fx, &fy)) return;
    int width = 0, height = 0;
    frame_size(&width, &height);
    const dmc_view view = frame_view();
    if (dmc_camera_mode()) {
        const std::string line = take(dmc_camera_focus_at(session_.get(), width, height, &view, fx, fy));
        say(line.empty() ? "Nothing in focus there." : line);
        frame_dirty_ = true;
        return;
    }
    dmc_pick_result pick = dmc_pick(session_.get(), width, height, &view, fx, fy, !room_name_.empty() && room_shown_);
    const int kind = pick.kind, marker = pick.marker, joint = pick.joint;
    const std::string name = copy(pick.joint_name);
    dmc_pick_result_free(&pick);
    if (kind == DMC_PICK_PLACED) {
        say("Placed on the floor.");
        frame_dirty_ = true;
    } else if (marker >= 0) {
        show_card(marker);
    } else if (kind == DMC_PICK_MODEL && joint >= 0) {
        say("Joint " + std::to_string(joint) + (name.empty() ? "" : ": " + name));
    }
}

void App::hold(int x, int y) {
    float fx = 0, fy = 0;
    if (!session_ || picture_ || dmc_camera_mode() || !to_frame(x, y, &fx, &fy)) return;
    int width = 0, height = 0;
    frame_size(&width, &height);
    const dmc_view view = frame_view();
    dmc_outcome outcome = dmc_hold(session_.get(), width, height, &view, fx, fy, true, false);
    handle(outcome, nullptr);
}

void App::toggle_fly() {
    if (!session_ || picture_) return;
    if (flying_) {
        leave_fly();
        say("Fly off");
    } else {
        int width = 0, height = 0;
        frame_size(&width, &height);
        const dmc_view view = frame_view();
        if (!dmc_fly_enter(session_.get(), width, height, &view)) return say("This view has no eye to fly from.");
        flying_ = true;
        spinning_ = false;
        say("Fly: W A S D move, arrows look, F leaves.");
    }
    held_.clear();
    frame_dirty_ = true;
}

void App::set_camera_option(std::size_t index, int option) {
    dmc_camera_settings* list = dmc_camera_settings_list();
    if (list == nullptr) return;
    const dmc_camera_setting* row = dmc_camera_settings_at(list, index);
    if (row != nullptr && index < camera_choices_.size() && option >= 0 && static_cast<std::size_t>(option) < row->option_count) {
        camera_choices_[index] = option;
        store(std::string{"camera."} + row->id, std::to_string(option));
        dmc_camera_follow_up follow{};
        if (dmc_camera_follow_up_of(row->key, option, &follow)) {
            for (std::size_t f = 0; f < follow.count; ++f)
                for (std::size_t i = 0; i < dmc_camera_settings_count(list) && i < camera_choices_.size(); ++i)
                    if (const dmc_camera_setting* other = dmc_camera_settings_at(list, i); other->key == follow.keys[f]) {
                        camera_choices_[i] = follow.options[f];
                        store(std::string{"camera."} + other->id, std::to_string(follow.options[f]));
                    }
            if (const std::string text = copy(follow.message); !text.empty()) say(text);
            dmc_camera_follow_up_free(&follow);
        }
        dmc_camera_set_choices(camera_choices_.data(), camera_choices_.size());
    }
    dmc_camera_settings_free(list);
    frame_dirty_ = dirty_ = true;
}

void App::toggle_viewfinder() {
    // Setting key 0 is the finder mode (spider/camera.h); option 0 is off.
    dmc_camera_settings* list = dmc_camera_settings_list();
    if (list == nullptr) return;
    std::size_t index = dmc_camera_settings_count(list);
    for (std::size_t i = 0; i < dmc_camera_settings_count(list); ++i)
        if (dmc_camera_settings_at(list, i)->key == 0) { index = i; break; }
    const bool found = index < dmc_camera_settings_count(list);
    dmc_camera_settings_free(list);
    if (!found) return;
    set_camera_option(index, dmc_camera_mode() ? 0 : 1);
    say(dmc_camera_mode() ? "Viewfinder on: click to focus, K locks the focus, P takes the picture." : "Viewfinder off");
}

namespace {
// dmc_camera_plan.format of a picture.
constexpr int kPhotoJpeg = 1, kPhotoWebp = 2, kPhotoRaw = 3, kPhotoRawJpeg = 4;

bool save_bytes(const fs::path& path, const std::vector<std::uint8_t>& bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return !bytes.empty() && out.flush().good();
}
bool save_jpeg(const fs::path& path, const RgbaPicture& image, int quality) {
    return save_bytes(path, dmcresource::spider::encode_jpeg(image.rgba, image.width, image.height, quality));
}
}  // namespace

void App::save_picture() {
    if (!session_) return;
    std::shared_ptr<RgbaPicture> image;
    image = take_image(dmc_render_export(session_.get()));
    if (!image && picture_) image = std::make_shared<RgbaPicture>(*picture_);
    if (!image && !frame_.rgba.empty()) image = std::make_shared<RgbaPicture>(frame_);
    if (!image) return say("There is no picture of this view to save.");
    choose_save(file_safe(title_) + " " + stamp() + ".png", [this, image](const fs::path& path) {
        say(png::SaveRgbaToPng(path, image->width, image->height, image->rgba.data())
                ? "Saved " + utf8(path) + " (" + std::to_string(image->width) + " x " + std::to_string(image->height) + ")."
                : "Could not write " + utf8(path) + ".");
    });
}

// The photo camera's picture as its settings say: PNG, JPEG, RAW or both,
// after the self-timer, one or a burst. `raw`: a RAW whatever the format is.
void App::take_photo(bool raw) {
    if (!session_ || picture_) return;
    int width = 0, height = 0;
    frame_size(&width, &height);
    const dmc_picture_run run = dmc_picture_begin(width, height, raw);
    choose_save(file_safe(title_) + " photo " + stamp() + dmc_picture_extension(run.format), [this, run](const fs::path& path) {
        photo_ = Photo{path, run};
        photo_step(0.0F);
    });
}

void App::photo_step(float seconds) {
    if (!photo_) return;
    char* line = nullptr;
    if (dmc_picture_advance(&photo_->run, seconds, &line)) return shoot();
    if (const std::string text = take(line); !text.empty()) say(text);
}

void App::shoot() {
    if (!photo_) return;
    if (!session_ || picture_) return photo_.reset();
    const dmc_picture_run photo = photo_->run;
    const fs::path path = from_utf8(take(dmc_picture_file(utf8(photo_->path).c_str(), photo.taken)));
    std::string line;
    if (photo.format >= kPhotoRaw) {
        fs::path developed;
        if (photo.format == kPhotoRawJpeg) (developed = path).replace_extension(".jpg");
        line = save_raw(path, developed) ? "Saved " + utf8(path) + (developed.empty() ? "." : " and its JPEG.") : "The camera took no RAW picture of this view.";
    } else {
        int width = 0, height = 0;
        frame_size(&width, &height);
        const dmc_view view = frame_view();
        const auto image = take_image(dmc_render_capture(session_.get(), false, width, height, &view, 60.0F));
        const bool ok = image && (photo.format == kPhotoJpeg ? save_jpeg(path, *image, photo.quality)
                                 : photo.format == kPhotoWebp ? save_bytes(path, dmcresource::spider::encode_webp(image->rgba, image->width, image->height))
                                                             : png::SaveRgbaToPng(path, image->width, image->height, image->rgba.data()));
        line = !image ? "The camera took no picture of this view."
               : ok   ? "Saved " + utf8(path) + " (" + std::to_string(image->width) + " x " + std::to_string(image->height) + ")."
                      : "Could not write " + utf8(path) + ".";
    }
    if (!dmc_picture_running(&photo)) photo_.reset();
    say(take(dmc_picture_line(&photo, line.c_str())));
}

bool App::save_raw(const fs::path& path, const fs::path& developed) {
#if defined(_WIN32)
    const int fd = _wopen(path.c_str(), _O_WRONLY | _O_CREAT | _O_TRUNC | _O_BINARY, _S_IREAD | _S_IWRITE);
#else
    const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
#endif
    if (fd < 0) return false;
    int width = 0, height = 0;
    frame_size(&width, &height);
    const dmc_view view = frame_view();
    dmc_image* picture = nullptr;
    bool ok = dmc_capture_dng(session_.get(), width, height, &view, 60.0F, fd, developed.empty() ? nullptr : &picture);
#if defined(_WIN32)
    _close(fd);
#else
    ::close(fd);
#endif
    const auto image = take_image(picture);
    std::error_code error;
    if (!ok) fs::remove(path, error);
    else if (!developed.empty()) ok = image && save_jpeg(developed, *image, dmc_camera_plan_of(false, width, height).quality);
    return ok;
}

// Video goes to Motion JPEG in AVI, written by the core (spider/camera_files.h):
// no codec needed, and every player and editor reads it. Each drawn frame is
// one video frame, so a slow computer records slowly but the film plays at
// its right speed.
void App::toggle_recording(bool ask) {
    if (recording_) {
        recording_ = false;
        const bool ok = video_ && video_->finish();
        video_.reset();
        film_sound_.reset();
        say(ok ? "Recorded " + std::to_string(video_frames_) + " frames." : "The video could not be written to its end (disk full?).");
        return;
    }
    if (!session_ || picture_) return;
    const std::string name = file_safe(title_) + " " + stamp() + ".avi";
    const auto begin = [this](const fs::path& path) {
        int width = 0, height = 0;
        frame_size(&width, &height);
        if (!session_ || !dmc_video_frame_size(width, height, &video_width_, &video_height_)) return say("This view cannot be recorded.");
        const dmc_camera_plan plan = dmc_camera_plan_of(true, width, height);
        video_fps_ = std::clamp(plan.fps, 1, 240);
        video_limit_ = plan.limit_seconds > 0 ? plan.limit_seconds * video_fps_ : 0;
        video_frames_ = 0;
        auto film = std::make_unique<dmcresource::spider::JpegFilm>();
        if (!film->begin(path, video_width_, video_height_, video_fps_, true)) return say("Could not write " + utf8(path) + ".");
        host_.stop_audio();
        video_ = std::move(film);
        film_sound_.reset(dmc_film_sound_new());
        dmc_video_begin();
        recording_ = true;
        say("Recording " + utf8(path) + ": Motion JPEG with sound.");
    };
    if (ask) return choose_save(name, begin);
    // Asked for from the phone: nobody may be here to answer a window.
    begin(free_picture_path(name));
}

void App::record_frame() {
    constexpr int quality = 88;
    int width = 0, height = 0;
    frame_size(&width, &height);
    std::vector<std::uint8_t> rgba(static_cast<std::size_t>(video_width_) * static_cast<std::size_t>(video_height_) * 4U);
    const dmc_view view = frame_view();
    if (dmc_video_frame(session_.get(), width, height, &view, rgba.data(), rgba.size()) == 0) {
        toggle_recording();
        return say("The view stopped drawing: the video ends here.");
    }
    const bool written = video_->add(rgba, quality);
    if (written) {
        // This frame's share of the sound; the shares add up to 48000 a second.
        const auto until = [this](std::int64_t frame) { return frame * DMC_FILM_SOUND_RATE / video_fps_; };
        const auto share = static_cast<std::size_t>(until(video_frames_ + 1) - until(video_frames_));
        std::vector<std::int16_t> sound(share * DMC_FILM_SOUND_CHANNELS);
        dmc_film_sound_read(film_sound_.get(), session_.get(), view_.motion_frame, clock_.playing, share, sound.data());
        (void)video_->add_sound(sound);
        ++video_frames_;
    }
    // The recorded frame is also what the window shows.
    painter_.forget();
    frame_ = {video_width_, video_height_, std::move(rgba)};
    frame_result_ = 1;
    if (!written || (video_limit_ > 0 && video_frames_ >= video_limit_)) toggle_recording();
}

// ---- Collision ----------------------------------------------------------------

void App::show_roles(std::uint32_t roles, int attack) {
    if (!session_) return;
    dmc_string_free(dmc_select_collision_roles(session_.get(), roles));
    attacks_.assign(dmc_collision_attack_ids(session_.get(), nullptr, 0), 0);
    dmc_collision_attack_ids(session_.get(), attacks_.data(), attacks_.size());
    roles_ = roles;
    attack_ = attack;
    say("Collision: " + take(dmc_select_collision_attack(session_.get(), attack)));
    frame_dirty_ = true;
}

void App::hide_collision() {
    roles_.reset();
    attack_ = -1;
    say("Collision off");
    frame_dirty_ = true;
}

// The steps are the core's (spider/tool_bar.h), the same as on every shell.
void App::hitbox_step(char* (*step)(dmc_session*, int*)) {
    if (!session_) return;
    int view = hitbox_view();
    const std::string text = take(step(session_.get(), &view));
    attacks_.assign(dmc_collision_attack_ids(session_.get(), nullptr, 0), 0);
    dmc_collision_attack_ids(session_.get(), attacks_.data(), attacks_.size());
    if (view == DMC_HITBOXES_HIDDEN) roles_.reset();
    else roles_ = view == DMC_HITBOXES_BODY ? kBodyRoles : static_cast<std::uint32_t>(DMC_COLLISION_HIT);
    attack_ = view >= 0 ? view : -1;
    say(text);
    frame_dirty_ = true;
}

int App::hitbox_view() const {
    return !roles_ ? DMC_HITBOXES_HIDDEN : *roles_ == kBodyRoles ? DMC_HITBOXES_BODY : attack_;
}

// ---- The bar of view tools ------------------------------------------------------

void App::build_tools() {
    if (painter_.busy()) return;  // the ones there are
    tools_.clear();
    dmc_tool_facts facts{};
    facts.uv_view = has(kBitUvMapView);
    facts.wireframe = switched(RenderFlag::Wireframe);
    facts.bones = switched(RenderFlag::Hierarchy);
    facts.shadows = shadows_shown();
    facts.bounds = switched(RenderFlag::Bounds);
    facts.normals = switched(RenderFlag::Normals);
    facts.stage_collision = switched(RenderFlag::RoomCollision);
    facts.sound_playing = sound_on();
    facts.flying = flying_;
    facts.info_shown = !panels_.empty() && panels_.front().title == "Info";
    facts.camera_tools = true;
    facts.recording = recording_;
    facts.hitboxes = hitbox_view();
    // As many rows as the buttons need: none is ever out of sight.
    constexpr int side = kTools - 12;
    int x = tools_rect_.x + 8, y = tools_rect_.y + 6;
    tool_rows_ = 1;
    for (const std::string& line : take_strings(dmc_tool_bar(session_.get(), &facts))) {
        const auto field = split_tabs(line, 6);
        if (field.size() != 6) continue;
        const int w = text_width(field[2]) + 18;
        if (x + w > tools_rect_.x + tools_rect_.w - 4 && x > tools_rect_.x + 8) {
            x = tools_rect_.x + 8;
            y += side + 6;
            ++tool_rows_;
        }
        tools_.push_back({{field[2], {x, y, w, side}, true, field[5] == "1", {}}, std::atoi(field[0].c_str()), field[3], field[4]});
        x += w + 6;
    }
}

void App::press_switch(int tool) {
    constexpr std::uint32_t shadows = render_flag(RenderFlag::Shadows), room = render_flag(RenderFlag::Room);
    std::uint32_t flags = switches_ | (shadows_shown() ? shadows : 0U);
    const std::string line = take(dmc_press_switch(session_.get(), tool, &flags));
    if (line.empty()) return;
    if (tool == DMC_TOOL_SHADOWS) shadows_ = (flags & shadows) != 0U;
    if ((flags & room) != 0U) room_shown_ = true;
    switches_ = flags & ~(shadows | room);
    say(line);
    frame_dirty_ = true;
}

void App::run_tool(int id) {
    switch (id) {
        case DMC_TOOL_OPEN: return run_companion(kOpenFile);
        case DMC_TOOL_RESET: reset_view(); break;
        case DMC_TOOL_EXPORT_PNG: return save_picture();
        case DMC_TOOL_WIREFRAME:
        case DMC_TOOL_BONES:
        case DMC_TOOL_SHADOWS:
        case DMC_TOOL_BOUNDS:
        case DMC_TOOL_NORMALS:
        case DMC_TOOL_STAGE_COLLISION: return press_switch(id);
        case DMC_TOOL_HITBOXES: return hitbox_step(dmc_next_hitboxes);
        case DMC_TOOL_BODY_COLLISION: return hitbox_step(dmc_toggle_body_collision);
        case DMC_TOOL_SOUND:
            if (sound_on()) stop_sound();
            else if (const auto sounds = take_menu(dmc_sound_menu(session_.get())); !sounds.empty()) play_file_sound(sounds.front().id);
            break;
        case DMC_TOOL_FLY: return toggle_fly();
        case DMC_TOOL_BREAK_ROOM:
            broken_ = !broken_;
            dmc_room_set_broken(broken_);
            say(broken_ ? "Stage objects broken" : "Stage objects intact");
            refresh_after_change();
            break;
        case DMC_TOOL_UV_MAPS: return open_uv_maps();
        case DMC_TOOL_GAME_CAMERA: return run_companion(kGameCamera);
        case DMC_TOOL_INFO: return toggle_panel("Info", [this] { return info_rows(); });
        case DMC_TOOL_CAMERA_MODE: toggle_viewfinder(); break;
        case DMC_TOOL_PICTURE: return take_photo(false);
        case DMC_TOOL_RAW_PICTURE: return take_photo(true);
        case DMC_TOOL_VIDEO: return toggle_recording();
        case DMC_TOOL_FOCUS_NEAR: say(take(dmc_camera_focus_ring(-1.0F))); break;
        case DMC_TOOL_FOCUS_FAR: say(take(dmc_camera_focus_ring(1.0F))); break;
        case DMC_TOOL_FOCUS_LOCK: say(take(dmc_camera_focus_lock())); break;
        case DMC_TOOL_LIGHTS: say(take(dmc_lights_view(session_.get()))); break;
        case DMC_TOOL_FLAT: {
            const std::string line = take(dmc_flat_view(session_.get()));
            show(session_, title_);
            say(line);
            break;
        }
        case DMC_TOOL_PLACES: say(take(dmc_places_view(session_.get()))); break;
        case DMC_TOOL_LIGHT_BEFORE: say(take(dmc_lights_step(session_.get(), -1))); break;
        case DMC_TOOL_LIGHT_NEXT: say(take(dmc_lights_step(session_.get(), 1))); break;
        case DMC_TOOL_TILT_LEFT: say(take(dmc_tilt_camera(-1))); break;
        case DMC_TOOL_TILT_RIGHT: say(take(dmc_tilt_camera(1))); break;
        case DMC_TOOL_POLARIZER: say(take(dmc_turn_filter())); break;
        case DMC_TOOL_LEVEL: dmc_camera_level(); say("Level"); break;
        case DMC_TOOL_CAMERA_SETTINGS: return toggle_panel("Photo camera", [this] { return camera_setting_rows(); });
        default: break;
    }
    frame_dirty_ = dirty_ = true;
}

// The right button on a tool: the list or report behind it.
void App::show_tool_detail(int id) {
    switch (id) {
        case DMC_TOOL_WIREFRAME: return show_text("Meshes", take(dmc_inspect(session_.get(), 2)));
        case DMC_TOOL_BONES: return show_text("Hierarchy", take(dmc_inspect(session_.get(), 3)));
        case DMC_TOOL_LIGHTS: return show_text("Lights", take(dmc_inspect(session_.get(), 4)));
        case DMC_TOOL_UV_MAPS: return show_text("UV", take(dmc_inspect(session_.get(), 1)));
        case DMC_TOOL_HITBOXES:
        case DMC_TOOL_BODY_COLLISION: return show_collision_report(true);
        case DMC_TOOL_STAGE_COLLISION: return show_collision_report(false);
        case DMC_TOOL_SOUND: return show_panel("Sounds", [this] {
            std::vector<Row> rows;
            for (const MenuRow& item : take_menu(dmc_sound_menu(session_.get())))
                rows.push_back(action(item.label, [this, sound = item.id] { play_file_sound(sound); }));
            return rows;
        });
        default: return;
    }
}

void App::show_collision_report(bool attack) {
    dmc_report* text = dmc_collision_report(session_.get(), attack);
    if (text == nullptr) return say("No collision to report.");
    std::vector<Row> lines;
    for (std::string& line : wrap(copy(dmc_report_summary(text)), 45)) lines.push_back(note(std::move(line)));
    for (std::size_t i = 0; i < dmc_report_group_count(text); ++i) {
        const dmc_report_group* group = dmc_report_group_at(text, i);
        const auto colour = group->rgb >= 0 ? static_cast<std::uint32_t>(group->rgb) : 0U;
        Row title = heading(copy(group->heading));
        title.colour = colour;
        lines.push_back(std::move(title));
        for (std::string& line : wrap(copy(group->lines), 45)) lines.push_back(note(std::move(line)));
    }
    const std::string title = copy(dmc_report_title(text));
    dmc_report_free(text);
    if (!attack) {
        std::vector<dmc_collision_kind> kinds(dmc_collision_kinds(session_.get(), nullptr, 0));
        kinds.resize(std::min(kinds.size(), dmc_collision_kinds(session_.get(), kinds.data(), kinds.size())));
        if (!kinds.empty()) lines.push_back(heading("Kinds shown now: " + std::to_string(kinds.size())));
        for (const dmc_collision_kind& kind : kinds) {
            char line[96];
            std::snprintf(line, sizeof line, "0x%08X  %zu records", static_cast<unsigned>(kind.flags), kind.count);
            lines.push_back(note(line, kind.rgb));
            std::snprintf(line, sizeof line, "    floor %zu / wall %zu / ceiling %zu", kind.floors, kind.walls, kind.ceilings);
            lines.push_back(note(line));
        }
    }
    show_panel(title, [lines] { return lines; });
}

void App::open_uv_maps() {
    Session gallery = adopt(dmc_open_uv_gallery(session_.get()));
    if (!gallery) return say("UV maps unavailable: incomplete bindings.");
    push(std::move(gallery), title_ + " UV");
}

// ---- Panels ---------------------------------------------------------------------

void App::show_panel(std::string title, std::function<std::vector<Row>()> build) {
    panels_.push_back({std::move(title), std::move(build), 0});
    layout();
    frame_dirty_ = dirty_ = true;
}

void App::toggle_panel(const std::string& title, std::function<std::vector<Row>()> build) {
    const bool same = !panels_.empty() && panels_.front().title == title;
    panels_.clear();
    if (!same) panels_.push_back({title, std::move(build), 0});
    layout();
    frame_dirty_ = dirty_ = true;
}

// A phone as the camera: everything said and every button is the core's.
void App::show_phone() {
    show_panel("Phone as camera", [this] {
        std::vector<Row> rows;
        dmc_menu* menu = dmc_phone_menu();
        if (menu == nullptr) return rows;
        for (const auto& line : wrap(copy(dmc_menu_message(menu)), 44)) rows.push_back(note(line, kText));
        // The code is made anew only when it changed.
        const int state = dmc_phone_state();
        if (state != DMC_PHONE_WAITING) phone_code_.reset();
        else if (!phone_code_) phone_code_ = take_image(dmc_phone_code(6));
        if (phone_code_) {
            Row code;
            code.kind = Row::Kind::Code;
            code.picture = phone_code_;
            rows.push_back(std::move(code));
        }
        for (const MenuRow& item : take_menu(menu))
            rows.push_back(action(item.label, [this, id = item.id] {
                phone_code_.reset();
                dmc_phone_press(id);
                dirty_ = true;
            }));
        return rows;
    });
}

// The phone's fingers, or the scene shared with its Reader. Once more after
// the end: what the hand left behind is let go.
void App::phone_step() {
    const int state = dmc_phone_state();
    const bool on = state != DMC_PHONE_OFF && state != DMC_PHONE_ENDED;
    if (!on && !phone_on_) return;
    phone_on_ = on;
    // Something inside the archive is this side's own business.
    const std::string file = source_ && !picture_ && stack_.empty() && selected_child_ < 0 ? source_->name : std::string{};
    const dmc_phone_here here{file.c_str(), dmc_weave_look_now(weave_.get()), view_rect_.w, view_rect_.h, !room_name_.empty() && room_shown_, recording_};
    const bool played = clock_.playing;
    view_.render_flags = frame_view().render_flags;
    dmc_phone_changed changed = dmc_phone_sync(picture_ ? nullptr : session_.get(), phone_clock_, &here, &clock_, &view_);
    if (changed.motion || changed.clock) {
        view_.motion_frame = clock_.frame;
        if (changed.motion) active_card_ = -1;
        if (clock_.playing && !played) play_cutscene_sound();
        dirty_ = true;
    }
    if (changed.view) frame_dirty_ = true;
    phone_flying_ = (phone_flying_ || changed.flying) && on;
    if (!on && !flying_ && session_) {
        // From where the hand left it, the orbit again.
        dmc_fly_leave(session_.get(), view_.yaw, view_.pitch);
        view_.pan_x = view_.pan_y = view_.dolly = 0.0F;
        frame_dirty_ = true;
    }
    if (changed.say != nullptr) say(changed.say);
    if (changed.record) toggle_recording(false);
    const int look = changed.look;
    const std::string open = changed.open != nullptr ? changed.open : "";
    dmc_phone_changed_free(&changed);
    // Both replace the session: last.
    if (look >= 0) weave(dmc_weave_look(weave_.get(), look));
    if (!open.empty()) open_shared(open);
}

// The file the other device shows: beside the open one, or in the game folder.
void App::open_shared(const std::string& name) {
    char* handle = library_ ? dmc_library_find(library_.get(), name.c_str(), utf8(near_folder_).c_str()) : nullptr;
    if (handle == nullptr) return say("The other device shows " + name + ". Open it here, too, or choose the game folder.");
    open(from_utf8(take(handle)));
}

// What is open, as a copy in Blender (spider/blender.h).
void App::open_in_blender() {
    if (!session_) return;
    const std::unique_ptr<dmc_handoff, void (*)(dmc_handoff*)> handoff(
        dmc_blender_make(session_.get(), title_.c_str(), has_motion() ? clock_.frame : std::numeric_limits<float>::quiet_NaN()), dmc_handoff_free);
    frame_dirty_ = true;
    blender_said_ = copy(dmc_handoff_message(handoff.get()));
    blender_waits_ = false;
    const std::uint8_t* bytes = nullptr;
    const char* name = nullptr;
    std::size_t size = 0;
    if (!dmc_handoff_model(handoff.get(), &name, &bytes, &size)) return say(blender_said_);
    blender_folder_ = host_.data_dir() / "blender" / from_utf8(name).stem();
    if (const std::string why = take(dmc_handoff_write(handoff.get(), utf8(blender_folder_).c_str())); !why.empty()) return say(why);
    show_blender(from_utf8(name));
    start_blender();
}

void App::start_blender() {
    const std::string program = take(dmc_blender_find(stored("blender").c_str()));
    if (program.empty()) {
        blender_state_ = "Blender was not found on this computer. Choose where it is, or save the copy and import it by hand.";
        dirty_ = true;
        return;
    }
    const std::string why = take(dmc_blender_open(program.c_str(), utf8(blender_folder_).c_str()));
    blender_waits_ = why.empty();
    blender_state_ = why.empty() ? "Blender is starting (" + program + ")\xE2\x80\xA6" : why;
    dirty_ = true;
}

void App::show_blender(const fs::path& model) {
    show_panel("Open in Blender", [this, model] {
        std::vector<Row> rows;
        for (const auto& line : wrap(blender_said_, 44)) rows.push_back(note(line, kText));
        for (const auto& line : wrap(blender_state_, 44)) rows.push_back(note(line, blender_waits_ ? kDim : kGood));
        rows.push_back(note("A copy: the game's file is not touched, and what you"));
        rows.push_back(note("change in Blender does not come back into it."));
        rows.push_back(action("Start Blender again", [this] { start_blender(); }));
        rows.push_back(action("Choose Blender\xE2\x80\xA6", [this] {
            choose_files("Blender's program", false, [this](const auto& p) {
                if (take(dmc_blender_find(utf8(p.front()).c_str())) != utf8(p.front())) return say("That is not a program this computer can start.");
                store("blender", utf8(p.front()));
                start_blender();
            });
        }));
        rows.push_back(action("Save the copy (.glb)\xE2\x80\xA6", [this, model] {
            choose_save(utf8(model), [this, model](const fs::path& path) {
                std::error_code error;
                fs::copy_file(blender_folder_ / model, path, fs::copy_options::overwrite_existing, error);
                say(error ? "Could not write " + utf8(path) + "." : "Saved " + utf8(path.filename()) + ".");
            });
        }));
        return rows;
    });
}

// Twice a second: what Blender said, the phone's window.
void App::look_around(float seconds) {
    if ((look_around_ += seconds) < 0.5F) return;
    look_around_ = 0.0F;
    if (blender_waits_) {
        if (std::string said = take(dmc_blender_result(utf8(blender_folder_).c_str())); !said.empty()) {
            blender_waits_ = false;
            blender_state_ = said;
            say(std::move(said));
            dirty_ = true;
        }
    }
    const bool now = !panels_.empty() && panels_.back().title == "Phone as camera";
    if (now || dmc_phone_state() != phone_state_) {
        phone_state_ = dmc_phone_state();
        dirty_ = true;
        // The question comes up wherever the user is.
        if (phone_state_ == DMC_PHONE_ASKING && !now) show_phone();
    }
}

void App::show_text(std::string title, std::string text, std::vector<Row> actions) {
    std::vector<Row> rows = std::move(actions);
    if (!text.empty()) rows.push_back(action("Save as text...", [this, title, text] { save_text(title, text); }));
    for (std::string& line : wrap(text.empty() ? "Nothing to show." : text, (kPanelWidth - 28) / kGlyphWidth))
        rows.push_back(note(std::move(line)));
    show_panel(std::move(title), [rows] { return rows; });
}

void App::save_text(const std::string& title, const std::string& text) {
    choose_save(file_safe((title_.empty() ? "" : title_ + " ") + title) + ".txt", [this, text](const fs::path& path) {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out << text << '\n';
        say(out.flush() ? "Saved " + utf8(path) + "." : "Could not write " + utf8(path) + ".");
    });
}

// Everything the shell keeps, as a first run; the user's files stay as they are.
void App::reset_saved() {
    store_.clear();
    save_store();
    rooms_.reset(dmc_base_rooms_new(nullptr));
    restore_preset(false);
    set_game_folder({});
    dmc_common_effects_clear();
    common_effects_.clear();
    common_folder_.clear();
    load_camera_choices();
    apply_settings();
    panels_.clear();
    layout();
    refresh_after_change();
    say("Settings, base rooms and the game folder are as on the first run.");
}

void App::show_card(int marker) {
    dmc_card* card = dmc_marker_card(marker);
    if (card == nullptr) return;
    std::vector<Row> rows;
    for (std::size_t i = 0; i < dmc_card_row_count(card); ++i) {
        const char *name = nullptr, *value = nullptr;
        if (!dmc_card_row(card, i, &name, &value)) continue;
        for (std::string& line : wrap(copy(name) + ": " + copy(value), (kPanelWidth - 28) / kGlyphWidth)) rows.push_back(note(std::move(line)));
    }
    for (const MenuRow& row : menu_rows(dmc_card_actions(card)))
        rows.push_back(action(row.label, [this, marker, id = row.id] {
            dmc_session* opened = nullptr;
            dmc_outcome outcome = dmc_run_card_action(marker, id, &opened);
            panels_.clear();
            layout();
            handle(outcome, opened);
        }));
    const std::string title = copy(dmc_card_title(card));
    dmc_card_free(card);
    panels_.clear();
    show_panel(title.empty() ? "Marker" : title, [rows] { return rows; });
}

dmc_shell_facts App::facts() const {
    dmc_shell_facts out{};
    out.root_scene = stack_.empty();
    out.assembled_pac_source = source_ && opened_as_ == DMC_OPENED_ASSEMBLED_PAC;
    out.stage_source = source_ && opened_as_ == DMC_OPENED_STAGE;
    out.room_loaded = !room_name_.empty();
    out.room_shown = room_shown_;
    out.recording = recording_;
    out.stage_sounds = true;
    return out;
}

// Every archive of the game by what it is, in the core's groups.
std::vector<Row> App::library_rows() {
    std::vector<Row> rows;
    if (const std::size_t count = dmc_library_count(library_.get()); count > 0)
        rows.push_back(action("Find a file...", [this] { show_search(); }, std::to_string(count) + " files"));
    for (const std::string& line : take_strings(dmc_library_volumes(library_.get())))
        if (const auto field = split_tabs(line, 2); field.size() == 2)
            for (const std::string& part : wrap(field[0] + ": " + field[1], 44)) rows.push_back(note(part));
    for (int group = 0; group < DMC_LIBRARY_GROUPS; ++group) {
        const auto items = library_group(group);
        if (items.empty()) continue;
        const std::string title = take(dmc_library_group_title(group));
        rows.push_back(action(title, [this, group, title] { show_library_group(group, title, 0); }, std::to_string(items.size())));
    }
    if (rows.empty()) rows.push_back(note("Choose the game folder, or open a file: its folder is listed here."));
    rows.push_back(action(game_folder_.empty() ? "Choose the game folder..." : "Change the game folder...", [this] {
        choose_folder("The game's files (stNNN.pac, static_effect.pac, snd_rNNN.pac)", [this](const fs::path& p) { set_game_folder(p); });
    }, game_folder_.empty() ? "" : utf8(game_folder_.filename())));
    return rows;
}

void App::show_library_group(int group, const std::string& title, int scroll) {
    show_panel(title, [this, group, title] {
        std::vector<Row> out;
        for (const LibraryItem& item : library_group(group)) {
            Row row = action(item.label, [this, group, title, path = item.path] {
                const int at = panels_.empty() ? 0 : panels_.back().scroll;
                open_from(path, [this, group, title, at] { show_library_group(group, title, at); });
            }, item.label + ".pac" == item.file ? "" : item.file);
            row.checked = item.path == source_path_;
            out.push_back(std::move(row));
        }
        return out;
    });
    panels_.back().scroll = scroll;
    layout();
}

// Every file of the library, loose or in a volume, by the words typed.
void App::show_search() {
    constexpr std::size_t limit = 300;
    const auto typed = std::make_shared<std::string>(search_words_);
    show_panel("Find a file", [this, typed, was = std::string{"\n"}, rows = std::vector<Row>{}]() mutable {
        if (was == *typed) return rows;
        was = *typed;
        std::size_t total = 0;
        const auto lines = take_strings(dmc_library_search(library_.get(), typed->c_str(), limit, &total));
        rows = {heading("Type: " + *typed + "_"),
                note(total == 0 ? "No file has these words." : total > lines.size() ? "The first " + std::to_string(lines.size()) + " of " + std::to_string(total) + ": type to narrow"
                                                                                  : std::to_string(total) + (total == 1 ? " file" : " files"))};
        for (const std::string& line : lines)
            if (const auto field = split_tabs(line, 3); field.size() == 3) {
                Row row = action(field[0], [this, typed, path = from_utf8(field[2])] {
                    // The words and the place in the list stay for the way back.
                    search_words_ = *typed;
                    search_scroll_ = panels_.empty() ? 0 : panels_.back().scroll;
                    open_from(path, [this] { show_search(); });
                });
                row.checked = from_utf8(field[2]) == source_path_;
                rows.push_back(std::move(row));
                for (std::string& part : wrap(field[1], 45)) rows.push_back(note(std::move(part)));
            }
        return rows;
    });
    panels_.back().typed = typed;
    panels_.back().scroll = search_scroll_;
    layout();
}

// The bytes of the open file and what each of them is: a part opens the parts in it.
void App::show_bytes() {
    struct State { std::uint64_t at{}; int part{}; std::string said; };
    const auto state = std::make_shared<State>();
    const auto typed = std::make_shared<std::string>();
    show_panel("Bytes and file map", [this, state, typed, of = session_, key = std::string{}, rows = std::vector<Row>{}]() mutable {
        if (session_ != of) { of = session_; *state = {}; key.clear(); }
        const std::string now = std::to_string(state->at) + "/" + std::to_string(state->part) + "/" + state->said + "/" + *typed;
        if (now == key) return rows;
        key = now;
        rows.clear();
        const auto page = take_strings(dmc_bytes_page(session_.get(), state->at, state->part, 16, 8));
        if (page.size() < 9) return rows = {note("The bytes of this file are not at hand.")};
        const auto number = [&page](std::size_t i) { return std::strtoull(page[i].c_str(), nullptr, 10); };
        const auto go = [this, state](std::uint64_t at, int part) {
            return [this, state, at, part] {
                *state = {at, part, {}};
                if (!panels_.empty()) panels_.back().scroll = 0;
                dirty_ = true;
            };
        };
        const std::uint64_t here = number(4);
        const int part = std::atoi(page[7].c_str()), up = std::atoi(page[8].c_str());
        rows.push_back(action("Find: " + *typed + "_", [this, state, typed, here] {
            const auto found = take_strings(dmc_bytes_find(session_.get(), typed->c_str(), here + 1));
            if (found.size() < 2) return;
            if (found[1].empty()) state->said = found[0];
            else *state = {std::strtoull(found[1].c_str(), nullptr, 10), -1, found[0]};
            if (!panels_.empty()) panels_.back().scroll = 0;
            dirty_ = true;
        }, "type, then Enter"));
        rows.push_back(note("0x1a0: a place. 4d 4f 44: bytes. 1.5f, 300i, 300w: a number. Or text."));
        if (!state->said.empty()) rows.push_back(note(state->said, kAccent));
        for (std::string& line : wrap(page[0], 45)) rows.push_back(heading(std::move(line)));
        for (std::string& line : wrap(page[1], 45)) rows.push_back(note(std::move(line)));
        std::istringstream bytes(page[2]);
        for (std::string line; std::getline(bytes, line);) rows.push_back(note(line, kText));
        if (up >= 0) rows.push_back(action("Up", go(0, -2 - up)));
        if (number(5) < here) rows.push_back(action("Bytes before", go(number(5), part)));
        if (number(6) > here) rows.push_back(action("Bytes after", go(number(6), part)));
        for (std::size_t i = 9; i + 3 < page.size(); i += 4) {
            rows.push_back(action(page[i], go(number(i + 2), std::atoi(page[i + 3].c_str()))));
            for (std::string& line : wrap(page[i + 1], 45)) rows.push_back(note(std::move(line)));
        }
        rows.push_back(action("Save the whole map as text...", [this] { save_text("File map", take(dmc_file_map(session_.get()))); }));
        return rows;
    });
    panels_.back().typed = typed;
    layout();
}

std::vector<Row> App::model_rows() {
    std::vector<Row> rows;
    if (!session_) return {note("Open a file first.")};
    if (!picture_) rows.push_back(action("Load motion...", [this] {
        choose_files("A motion (MOT or a motion PAC)", false, [this](const auto& p) { load_motion_file(p.front()); });
    }));
    if (!cards_.empty()) rows.push_back(action("Motions", [this] {
        show_panel("Motions", [this] {
            std::vector<Row> out;
            for (std::size_t i = 0; i < cards_.size(); ++i) {
                const MotionCard& card = cards_[i];
                if (card.separator) out.push_back(heading(card.kind.empty() ? card.stem : card.kind));
                Row row = action(card.name, [this, i] { play_card(i, -1); }, card.description);
                row.checked = active_card_ == static_cast<int>(i);
                out.push_back(std::move(row));
                for (const ScriptButton& script : card.scripts)
                    out.push_back(action("    " + script.label, [this, i, id = script.script] { play_card(i, id); }, script.description));
            }
            return out;
        });
    }, std::to_string(cards_.size())));
    if (variants_.size() > 1) rows.push_back(action("Look", [this] {
        show_panel("Look", [this] {
            std::vector<Row> out;
            for (std::size_t i = 0; i < variants_.size(); ++i) {
                Row row = action(variants_[i], [this, i] { weave(dmc_weave_look(weave_.get(), static_cast<int>(i))); });
                row.checked = dmc_weave_look_now(weave_.get()) == static_cast<int>(i);
                out.push_back(std::move(row));
            }
            return out;
        });
    }, variants_[static_cast<std::size_t>(dmc_weave_look_now(weave_.get()))]));
    if (const auto pacs = kit(); !pacs.empty()) {
        std::string group;
        for (const KitItem& item : pacs) {
            if (item.title != group) rows.push_back(heading(group = item.title));
            Row row = action(item.label, [this, file = item.file] { weave(dmc_weave_toggle(weave_.get(), file.c_str())); }, item.path.empty() ? "not beside it" : item.file, !item.path.empty());
            row.checked = item.on;
            rows.push_back(std::move(row));
        }
        rows.push_back(action("Add the whole kit (no DT)", [this] { weave(dmc_weave_whole(weave_.get())); }));
    }
    const dmc_shell_facts shell = facts();
    if (dmc_companion* menu = dmc_companion_menu(session_.get(), &shell)) {
        for (const auto& [part, title] : {std::pair{DMC_COMPANION_ROWS, "Actions"}, {DMC_COMPANION_MORE, "Other actions"}}) {
            const auto items = menu_rows(dmc_companion_get(menu, part));
            if (!items.empty()) rows.push_back(heading(title));
            for (const MenuRow& item : items) {
                if (item.id == kEffects || item.id == kActions) continue;  // listed below
                const auto [label, detail] = split_line(item.label);
                rows.push_back(action(label, [this, id = item.id] { run_companion(id); }, detail));
            }
        }
        dmc_companion_free(menu);
    }
    if (!picture_)
        if (const auto actions = take_menu(dmc_action_menu(session_.get())); !actions.empty())
            rows.push_back(action("Actions", [this] {
                show_panel("Actions", [this] {
                    std::vector<Row> out;
                    if (!session_) return out;
                    for (const MenuRow& item : take_menu(dmc_action_menu(session_.get())))
                        out.push_back(action(split_line(item.label).first, [this, id = item.id] {
                            active_card_ = -1;
                            motion_loaded(take(dmc_load_action(session_.get(), id)));
                        }, split_line(item.label).second));
                    return out;
                });
            }, std::to_string(actions.size())));
    if (!picture_)
        if (const auto effects = take_menu(dmc_effect_menu(session_.get())); !effects.empty())
            rows.push_back(action("Effects", [this] {
                show_panel("Effects", [this] {
                    std::vector<Row> out;
                    if (!session_) return out;
                    for (const MenuRow& item : take_menu(dmc_effect_menu(session_.get())))
                        out.push_back(action(split_line(item.label).first, [this, id = item.id] {
                            dmc_outcome outcome = dmc_play_effect(session_.get(), id);
                            handle(outcome, nullptr);
                        }, split_line(item.label).second));
                    return out;
                });
            }, std::to_string(effects.size())));
    if (const auto events = take_strings(dmc_class_events(session_.get())); !events.empty()) {
        rows.push_back(heading("Events"));
        for (std::size_t i = 0; i < events.size(); ++i)
            rows.push_back(action(events[i], [this, i, name = events[i]] {
                say(dmc_trigger_class_event(session_.get(), i) ? "Event: " + name : "This event fires only while one of the class's scripts plays (Motions).");
                frame_dirty_ = true;
            }));
    }
    if (const auto sounds = take_menu(dmc_sound_menu(session_.get())); !sounds.empty()) {
        rows.push_back(heading("Sounds"));
        for (const MenuRow& item : sounds)
            rows.push_back(action(item.label, [this, id = item.id] { play_file_sound(id); }));
        rows.push_back(action("Stop the sound", [this] { stop_sound(); }));
    }
    return rows;
}

// The base room menu's rows (spider/companion_menu.h) and the parts they stand for.
static int room_part_of(int row) {
    return row == kStageEffects ? DMC_ROOM_PART_EFFECTS : row == kStageConfig ? DMC_ROOM_PART_CONFIG : row == kSounds ? DMC_ROOM_PART_SOUNDS : DMC_ROOM_PART_ROOM;
}

std::vector<Row> App::room_rows() {
    std::vector<Row> rows{heading("Base room")};
    for (int i = 1; i <= kPresets; ++i) {
        const std::string file = take(dmc_base_rooms_room(rooms_.get(), i));
        const std::string label = file.empty() ? "empty" : take(dmc_preset_label(utf8(from_utf8(file).filename()).c_str()));
        Row row = action("Base room " + std::to_string(i), [this, i] {
            if (dmc_base_rooms_choose(rooms_.get(), i)) restore_preset(true);
        }, label);
        row.checked = preset() == i;
        rows.push_back(std::move(row));
    }
    const dmc_shell_facts shell = facts();
    for (const MenuRow& item : take_menu(dmc_base_room_menu_facts(&shell))) {
        const auto [label, detail] = split_line(item.label);
        Row row = action(label, [this, id = item.id] {
            choose_files("An archive of the base room", false, [this, id](const auto& p) { load_room_part(room_part_of(id), p.front()); });
        }, detail);
        row.colour = item.warn ? kWarn : item.ready ? kGood : 0U;
        if (item.ready || item.warn) row.remove = [this, id = item.id] { remove_room_part(room_part_of(id)); };
        rows.push_back(std::move(row));
    }
    if (const auto rooms = library_group(DMC_LIBRARY_STAGES); !rooms.empty()) rows.push_back(action("Room from the game's files", [this] {
        show_panel("Rooms", [this] {
            std::vector<Row> out;
            for (const LibraryItem& item : library_group(DMC_LIBRARY_STAGES))
                out.push_back(action(item.label, [this, path = item.path] { load_room_part(DMC_ROOM_PART_ROOM, path); }));
            return out;
        });
    }, std::to_string(rooms.size())));
    if (!room_name_.empty()) {
        rows.push_back(toggle_row("Show the base room", room_shown_, [this] { run_companion(kRoomToggle); }));
        rows.push_back(action("Next spot", [this] { next_spot(); }, "N"));
        if (const auto spawns = take_strings(dmc_base_spawn_points()); !spawns.empty())
            rows.push_back(action("Spawn points", [this] {
                show_panel("Spawn points", [this] {
                    std::vector<Row> out;
                    const auto names = take_strings(dmc_base_spawn_points());
                    for (std::size_t i = 0; i < names.size(); ++i)
                        out.push_back(action(names[i], [this, i] {
                            const bool placed = dmc_place_at_spawn(static_cast<int>(i));
                            say(placed ? "On spawn point " + std::to_string(i + 1) + "." : "That spawn point is not on the floor.");
                            if (placed) keep_spawn(static_cast<int>(i));
                            frame_dirty_ = true;
                        }));
                    return out;
                });
            }, std::to_string(spawns.size())));
        rows.push_back(action("Remove the room and its archives", [this] { remove_room_part(-1); }));
    }
    if (const auto sounds = take_menu(dmc_room_sound_menu(0)); !sounds.empty())
        rows.push_back(action("Room sounds", [this] {
            show_panel("Room sounds", [this] {
                std::vector<Row> out{action("Stop the sound", [this] { stop_sound(); })};
                for (const MenuRow& item : take_menu(dmc_room_sound_menu(0)))
                    out.push_back(action(item.label, [this, id = item.id] {
                        dmc_pcm pcm = dmc_room_sound_pcm(0, id);
                        play_pcm(pcm);
                    }));
                return out;
            });
        }, std::to_string(sounds.size())));
    rows.push_back(heading("Game folder"));
    rows.push_back(action(game_folder_.empty() ? "Choose the game folder..." : "Change the game folder...", [this] {
        choose_folder("The game's files (stNNN.pac, static_effect.pac, snd_rNNN.pac)", [this](const fs::path& p) { set_game_folder(p); });
    }, game_folder_.empty() ? "" : utf8(game_folder_.filename())));
    if (!game_folder_.empty()) rows.push_back(action("Forget the game folder", [this] { set_game_folder({}); }));
    return rows;
}

std::vector<Row> App::scene_rows() {
    std::vector<Row> rows;
    if (session_) {
        const dmc_shell_facts shell = facts();
        if (dmc_companion* menu = dmc_companion_menu(session_.get(), &shell)) {
            const auto items = menu_rows(dmc_companion_get(menu, DMC_COMPANION_STAGE_OPS));
            if (!items.empty()) rows.push_back(heading("Opened stage"));
            for (const MenuRow& item : items) {
                const auto [label, detail] = split_line(item.label);
                Row row = action(label, [this, id = item.id] { run_companion(id); }, detail);
                row.colour = item.warn ? kWarn : item.ready ? kGood : 0U;
                rows.push_back(std::move(row));
            }
            dmc_companion_free(menu);
        }
        if (has(kBitBreakRoom)) rows.push_back(toggle_row("Broken", broken_, [this] {
            broken_ = !broken_;
            dmc_room_set_broken(broken_);
            refresh_after_change();
        }));
        if (has(kBitHitboxes)) {
            rows.push_back(heading("Character collision"));
            rows.push_back(action("Next hitboxes", [this] { hitbox_step(dmc_next_hitboxes); }, "H"));
            rows.push_back(toggle_row("Body (hurt + push)", roles_ == kBodyRoles, [this] {
                hitbox_step(dmc_toggle_body_collision);
            }));
            if (roles_) {
                for (const int id : attacks_) {
                    Row row = action("    Entry " + std::to_string(id), [this, id] { show_roles(roles_.value_or(7U), id); });
                    row.checked = attack_ == id;
                    rows.push_back(std::move(row));
                }
                rows.push_back(action("Hide the collision", [this] { hide_collision(); }));
            }
        }
        if (has(kBitHitboxes)) rows.push_back(action("Character collision report", [this] { show_collision_report(true); }));
        if (dmc_stage_collision_source_count(session_.get()) > 0 || (!room_name_.empty() && dmc_room_collision_source_count() > 0)) {
            rows.push_back(heading("Stage collision"));
            rows.push_back(toggle_row("Show the stage collision", switched(RenderFlag::RoomCollision), [this] { press_switch(DMC_TOOL_STAGE_COLLISION); }));
            rows.push_back(action("Stage collision report", [this] { show_collision_report(false); }));
        }
    }
    for (Row& row : room_rows()) rows.push_back(std::move(row));
    rows.push_back(heading("Common effects"));
    Row common = action("static_effect.pac", [this] {
        choose_files("The game's common effects (static_effect.pac)", false, [this](const auto& p) {
            const auto file = read_source(p.front());
            const std::string detail = file ? take(dmc_common_effects_load(file->name.c_str(), file->bytes.data(), file->bytes.size())) : "";
            if (detail.empty()) return say("That is not an effect bank.");
            common_effects_ = file->name;
            common_folder_ = p.front().parent_path();
            say(detail);
            refresh_after_change();
        });
    }, common_effects_.empty() ? "not loaded" : "loaded");
    if (!common_effects_.empty()) {
        common.colour = kGood;
        common.remove = [this] { dmc_common_effects_clear(); common_effects_.clear(); common_folder_.clear(); refresh_after_change(); };
    }
    rows.push_back(std::move(common));
    return rows;
}

std::vector<Row> App::inspect_rows() {
    if (!session_) return {note("Open a file first.")};
    std::vector<Row> rows;
    if (has(kBitWireframe)) rows.push_back(toggle_row("Wireframe", switched(RenderFlag::Wireframe), [this] { press_switch(DMC_TOOL_WIREFRAME); }));
    if (has(kBitHierarchy)) rows.push_back(toggle_row("Bones", switched(RenderFlag::Hierarchy), [this] { press_switch(DMC_TOOL_BONES); }));
    if (!picture_) {
        rows.push_back(toggle_row("Bounds", switched(RenderFlag::Bounds), [this] { press_switch(DMC_TOOL_BOUNDS); }));
        rows.push_back(toggle_row("Normals", switched(RenderFlag::Normals), [this] { press_switch(DMC_TOOL_NORMALS); }));
    }
    for (const auto& [topic, title] : {std::pair{2, "Meshes"}, {3, "Hierarchy"}, {1, "UV"}})
        rows.push_back(action(title, [this, topic, title] { show_text(title, take(dmc_inspect(session_.get(), topic))); }));
    if (has(kBitUv) && !picture_) rows.push_back(action("UV maps, one per texture", [this] { open_uv_maps(); }));
    if (dmc_has_dual_preview(session_.get())) rows.push_back(toggle_row("The core's Info picture", dmc_info_preview_active(session_.get()), [this] {
        if (dmc_set_info_preview(session_.get(), !dmc_info_preview_active(session_.get()))) {
            const Session same = session_;
            const auto stack = stack_;
            show(same, title_);
            stack_ = stack;
        }
    }));
    rows.push_back(action("Bytes and file map", [this] { show_bytes(); }));
    rows.push_back(action("Diagnostics", [this] { run_companion(kDiagnostics); }));
    if (!picture_) rows.push_back(action("Benchmark (10 s)", [this] {
        int width = 0, height = 0;
        frame_size(&width, &height);
        const dmc_view view = frame_view();
        const std::string line = "max side " + std::to_string(applied_.max_side) + ", shadows " + (applied_.shadows ? "on" : "off");
        show_text("Benchmark", take(dmc_benchmark(session_.get(), width, height, &view, std::numeric_limits<float>::quiet_NaN(), 10.0F, line.c_str())));
    }, "the window waits"));
    return rows;
}

std::vector<Row> App::camera_rows() {
    if (!session_ || picture_) return {note("Open a model or a stage first."), action("Save the picture as PNG...", [this] { save_picture(); }, {}, session_ != nullptr)};
    return {
        action("Reset the view", [this] { reset_view(); }, "0"),
        toggle_row("Fly", flying_, [this] { toggle_fly(); }),
        toggle_row("Follow the motion", view_.follow, [this] { view_.follow = !view_.follow; frame_dirty_ = true; }),
        toggle_row("Viewfinder (camera mode)", dmc_camera_mode(), [this] { toggle_viewfinder(); }),
        action("Photo camera settings", [this] { show_panel("Photo camera", [this] { return camera_setting_rows(); }); }),
        heading("Pictures and video"),
        action("Take a picture...", [this] { take_photo(false); }, "P"),
        action("Take a RAW picture (DNG)...", [this] { take_photo(true); }),
        action(recording_ ? "Stop recording" : "Record a video (AVI)...", [this] { toggle_recording(); }),
        action("Export the view as PNG...", [this] { save_picture(); }),
    };
}

std::vector<Row> App::part_rows() {
    std::vector<Row> rows;
    dmc_parts* parts = session_ ? dmc_parts_list(session_.get()) : nullptr;
    if (parts == nullptr || dmc_parts_count(parts) == 0) {
        if (parts != nullptr) dmc_parts_free(parts);
        return {note("This model has no separate parts.")};
    }
    std::vector<std::string> host_nodes;
    if (const dmc_part* host = dmc_parts_at(parts, 0))
        for (std::size_t n = 0; n < host->node_count; ++n) host_nodes.push_back(copy(host->node_names[n]));
    for (std::size_t i = 0; i < dmc_parts_count(parts); ++i) {
        const dmc_part* part = dmc_parts_at(parts, i);
        rows.push_back(heading(std::to_string(i) + " " + copy(part->name)));
        for (std::string& line : wrap(copy(part->state), 45)) rows.push_back(note(std::move(line)));
        if (i == 0) continue;
        rows.push_back(action("Hang from a joint of part 0", [this, i, host_nodes] {
            show_panel("Joint for part " + std::to_string(i), [this, i, host_nodes] {
                std::vector<Row> out;
                for (std::size_t n = 0; n < host_nodes.size(); ++n)
                    out.push_back(action(std::to_string(n) + " " + host_nodes[n], [this, i, n] {
                        say("Part " + std::to_string(i) + ": " + take(dmc_part_attach(session_.get(), 0, i, static_cast<std::uint32_t>(n))));
                        frame_dirty_ = true;
                    }));
                return out;
            });
        }, part->default_attachment >= 0 ? "by default " + std::to_string(part->default_attachment) : ""));
        rows.push_back(action("Back to its own place", [this, i] {
            say("Part " + std::to_string(i) + ": " + take(dmc_part_reset(session_.get(), i)));
            frame_dirty_ = true;
        }));
        rows.push_back(action("PTX for this part...", [this, i] {
            choose_files("PTX textures for the part", false, [this, i](const auto& p) {
                const auto file = read_source(p.front());
                const bool ok = file && dmc_attach_ptx(session_.get(), static_cast<int>(i), file->name.c_str(), file->bytes.data(), file->bytes.size());
                say(ok ? file->name + " attached." : "The textures could not be attached: see Info.");
                refresh_after_change();
            });
        }));
    }
    dmc_parts_free(parts);
    return rows;
}

std::vector<Row> App::texture_rows() {
    if (!session_ || picture_) return {note("Open a model first.")};
    std::vector<Row> rows;
    for (std::string& line : wrap("A PNG or DDS of your own over a texture, seen on the model. Nothing is written; its x brings the original back. "
                                  "Export saves the original as a PNG to edit. Dropping a picture on a row replaces that texture.", 45))
        rows.push_back(note(std::move(line)));
    const std::size_t count = dmc_texture_count(session_.get());
    if (count == 0) rows.push_back(note("This file draws no textures."));
    for (std::size_t slot = 0; slot < count; ++slot) {
        int width = 0, height = 0;
        bool over = false;
        char* name = nullptr;
        if (!dmc_texture_info(session_.get(), slot, &width, &height, &over, &name)) continue;
        const std::string shown = take(name);
        Row row = action("#" + std::to_string(slot) + "  " + std::to_string(width) + " x " + std::to_string(height), [this, slot] {
            choose_files("A PNG or DDS for texture #" + std::to_string(slot), false, [this, slot](const auto& p) {
                const auto file = read_source(p.front());
                if (!file || !session_) return say("Could not read the picture.");
                char* text = nullptr;
                dmc_texture_override(session_.get(), slot, file->name.c_str(), file->bytes.data(), file->bytes.size(), &text);
                say(take(text));
                frame_dirty_ = dirty_ = true;
            });
        }, over ? "shows " + (shown.empty() ? "a picture" : shown) : "replace...");
        row.kind = Row::Kind::Picture;
        row.picture = take_image(dmc_texture_image(session_.get(), slot, 64, false));
        if (over) {
            row.colour = kWarn;
            row.remove = [this, slot] { dmc_texture_restore(session_.get(), slot); say("Texture #" + std::to_string(slot) + ": the original again."); frame_dirty_ = true; };
        }
        rows.push_back(std::move(row));
        rows.push_back(action("    Export #" + std::to_string(slot) + " as PNG...", [this, slot] {
            const auto image = take_image(dmc_texture_image(session_.get(), slot, 0, true));
            if (!image) return say("This texture has no picture.");
            choose_save("texture_" + std::to_string(slot) + ".png", [this, image](const fs::path& path) {
                say(png::SaveRgbaToPng(path, image->width, image->height, image->rgba.data()) ? "Saved " + utf8(path) + "." : "Could not write " + utf8(path) + ".");
            });
        }));
    }
    return rows;
}

std::vector<Row> App::settings_rows() {
    std::vector<Row> rows;
    dmc_settings* schema = dmc_settings_schema(true);
    if (schema == nullptr) return rows;
    std::string section;
    for (std::size_t i = 0; i < dmc_settings_count(schema); ++i) {
        const dmc_setting_row* row = dmc_settings_row(schema, i);
        if (row == nullptr || row->control == DMC_SETTING_SLOT || row->choice_count == 0 || (row->room_only && room_name_.empty())) continue;
        if (copy(row->section) != section) rows.push_back(heading(section = copy(row->section)));
        const std::string key = copy(row->key);
        const float value = std::strtof(stored("view." + key, std::to_string(row->fallback)).c_str(), nullptr);
        const std::size_t chosen = std::min(dmc_settings_selected(row, value), row->choice_count - 1);
        std::vector<std::string> choices;
        std::vector<float> values;
        for (std::size_t c = 0; c < row->choice_count; ++c) {
            choices.push_back(copy(row->choices[c]));
            values.push_back(row->values[c]);
        }
        rows.push_back(action(copy(row->label), [this, key, choices, values, label = copy(row->label), hint = copy(row->hint)] {
            show_panel(label, [this, key, choices, values, hint] {
                std::vector<Row> out;
                for (std::string& line : wrap(hint, 45)) out.push_back(note(std::move(line)));
                for (std::size_t c = 0; c < choices.size(); ++c) {
                    Row choice = action(choices[c], [this, key, value = values[c]] {
                        store("view." + key, std::to_string(value));
                        apply_settings();
                        panels_.pop_back();
                        layout();
                    });
                    const auto kept = store_.find("view." + key);
                    choice.checked = kept != store_.end() && std::abs(std::strtof(kept->second.c_str(), nullptr) - values[c]) < 1e-4F;
                    out.push_back(std::move(choice));
                }
                return out;
            });
        }, choices[chosen]));
    }
    dmc_settings_free(schema);
    rows.push_back(heading("More"));
    rows.push_back(action("Photo camera", [this] { show_panel("Photo camera", [this] { return camera_setting_rows(); }); }));
    rows.push_back(action("Mouse and keys", [this] { run_companion(kGestures); }));
    rows.push_back(action("Reset saved data...", [this] {
        show_panel("Reset saved data?", [this] {
            return std::vector<Row>{note("Settings, base rooms and the game"), note("folder go back to a first run."), note("Your game files are not touched."),
                                    action("Reset", [this] { reset_saved(); })};
        });
    }));
    rows.push_back(action("About", [this] {
        show_text("About", take(dmc_welcome_text(DMC_READER_VERSION, take(dmc_build_identity()).c_str())) + "\n\nShell: " + host_.platform_name() +
                               "\nC API " + std::to_string(dmc_api_version()) + " (built for " + std::to_string(DMC_API_VERSION) + ")");
    }));
    return rows;
}

std::vector<Row> App::camera_setting_rows() {
    std::vector<Row> rows;
    dmc_camera_settings* list = dmc_camera_settings_list();
    if (list == nullptr) return rows;
    std::string section;
    for (std::size_t i = 0; i < dmc_camera_settings_count(list) && i < camera_choices_.size(); ++i) {
        const dmc_camera_setting* s = dmc_camera_settings_at(list, i);
        if (s->option_count == 0) continue;
        if (copy(s->section) != section) rows.push_back(heading(section = copy(s->section)));
        std::vector<std::string> options;
        for (std::size_t o = 0; o < s->option_count; ++o) options.push_back(copy(s->options[o]));
        const auto chosen = static_cast<std::size_t>(std::clamp(camera_choices_[i], 0, static_cast<int>(options.size()) - 1));
        rows.push_back(action(copy(s->label), [this, i, options, label = copy(s->label), hint = copy(s->hint)] {
            show_panel(label, [this, i, options, hint] {
                std::vector<Row> out;
                for (std::string& line : wrap(hint, 45)) out.push_back(note(std::move(line)));
                for (std::size_t o = 0; o < options.size(); ++o) {
                    Row option = action(options[o], [this, i, o] { set_camera_option(i, static_cast<int>(o)); });
                    option.checked = camera_choices_[i] == static_cast<int>(o);
                    out.push_back(std::move(option));
                }
                return out;
            });
        }, options[chosen]));
    }
    dmc_camera_settings_free(list);
    return rows;
}

std::vector<Row> App::info_rows() {
    if (!session_) return {note("Open a file first.")};
    std::vector<Row> rows;
    if (!health_report_.empty()) {
        rows.push_back(heading("File health"));
        rows.back().colour = health_ >= 2 ? kBad : health_ == 1 ? kWarn : kGood;
        for (std::string& line : wrap(health_report_, 45)) rows.push_back(note(std::move(line)));
    }
    std::vector<dmc_staged_file> staged;
    for (const auto& [role, name] : staged_) staged.push_back({role.c_str(), name.c_str()});
    const std::string back = stack_.empty() ? "" : stack_.back().title;
    rows.push_back(heading("Info"));
    std::string info = take(dmc_info_text(session_.get(), title_.c_str(), stack_.size(), back.c_str(), staged.data(), staged.size()));
    rows.push_back(action("Save as text...", [this, all = info + (health_report_.empty() ? "" : "\n\nFILE HEALTH\n" + health_report_)] { save_text("Info", all); }));
    for (std::string& line : wrap(info, 45))
        rows.push_back(note(std::move(line)));
    return rows;
}

// ---- Choosing files ---------------------------------------------------------------

void App::choose_files(const std::string& title, bool many, std::function<void(const std::vector<fs::path>&)> done) {
    std::vector<fs::path> paths;
    switch (host_.open_files(title, many, &paths)) {
        case DialogResult::Chosen: if (!paths.empty()) done(paths); break;
        case DialogResult::Cancelled: break;
        case DialogResult::Unavailable: browse(title, from_utf8(stored("browse.folder")), false, std::move(done)); break;
    }
    dirty_ = true;
}

void App::choose_folder(const std::string& title, std::function<void(const fs::path&)> done) {
    fs::path path;
    switch (host_.pick_folder(title, &path)) {
        case DialogResult::Chosen: done(path); break;
        case DialogResult::Cancelled: break;
        case DialogResult::Unavailable:
            browse(title, from_utf8(stored("browse.folder")), true, [done](const auto& paths) { done(paths.front()); });
            break;
    }
    dirty_ = true;
}

// Without a dialog: the pictures folder, under a name that is free.
fs::path App::free_picture_path(const std::string& name) {
    std::error_code error;
    const fs::path folder = host_.pictures_dir(), wanted = from_utf8(file_safe(name));
    fs::create_directories(folder, error);
    fs::path path = folder / wanted;
    for (int i = 2; fs::exists(path, error) && i < 10'000; ++i) {
        path = folder / wanted.stem();
        path += " (" + std::to_string(i) + ")";
        path += wanted.extension();
    }
    return path;
}

void App::choose_save(const std::string& name, std::function<void(const fs::path&)> done) {
    fs::path path;
    switch (host_.save_file("Save", file_safe(name), &path)) {
        case DialogResult::Chosen: done(path); break;
        case DialogResult::Cancelled: break;
        case DialogResult::Unavailable: done(free_picture_path(name)); break;
    }
    dirty_ = true;
}

void App::browse(const std::string& title, fs::path folder, bool folders_only,
                 std::function<void(const std::vector<fs::path>&)> done) {
    std::error_code error;
    if (folder.empty() || !fs::is_directory(folder, error))
        folder = source_path_.empty() ? fs::current_path(error) : source_path_.parent_path();
    std::vector<std::pair<std::string, fs::path>> folders, files;
    for (fs::directory_iterator at{folder, fs::directory_options::skip_permission_denied, error}, end; !error && at != end; at.increment(error)) {
        const std::string name = utf8(at->path().filename());
        std::error_code ignored;
        if (name.starts_with(".")) continue;
        (at->is_directory(ignored) ? folders : files).emplace_back(lower(name), at->path());
    }
    std::sort(folders.begin(), folders.end());
    std::sort(files.begin(), files.end());
    store("browse.folder", utf8(folder));
    std::vector<Row> rows{note(utf8(folder))};
    // The panel is replaced as folders are walked; Back leaves the list.
    const auto enter = [this, title, folders_only, done](const fs::path& next) {
        return [this, title, folders_only, done, next] {
            if (!panels_.empty()) panels_.pop_back();
            browse(title, next, folders_only, done);
        };
    };
    if (folders_only) rows.push_back(action("Use this folder", [this, done, folder] {
        if (!panels_.empty()) panels_.pop_back();
        layout();
        done({folder});
    }));
    if (folder.has_parent_path() && folder.parent_path() != folder) rows.push_back(action("..", enter(folder.parent_path())));
    for (const auto& [name, path] : folders) rows.push_back(action(utf8(path.filename()) + "/", enter(path)));
    if (!folders_only)
        for (const auto& [name, path] : files)
            rows.push_back(action(utf8(path.filename()), [this, done, path = path] {
                if (!panels_.empty()) panels_.pop_back();
                layout();
                done({path});
            }));
    show_panel(title, [rows] { return rows; });
}

// ---- Layout and drawing --------------------------------------------------------------

void App::resized(int width, int height) {
    if (width <= 0 || height <= 0 || (width == canvas_.width() && height == canvas_.height())) return;
    canvas_.resize(width, height);
    layout();
    frame_dirty_ = dirty_ = true;
}

void App::layout() {
    const int width = canvas_.width(), height = canvas_.height();
    const Rect before = view_rect_;
    const int strip = cards_.empty() ? 0 : kStrip;
    const int bottom = height - kStatus;
    files_rect_ = {0, kHeader, list_owner_ && files_shown_ ? std::min(kFiles, width / 3) : 0, bottom - kHeader};
    const int panel = panels_.empty() ? 0 : std::min(kPanelWidth, width - files_rect_.w - 64);
    panel_rect_ = {width - panel, kHeader, panel, bottom - kHeader};
    const int across = std::max(1, width - files_rect_.w - panel);
    tools_rect_ = {files_rect_.w, 0, across, 0};
    build_tools();
    const int tools = height > 320 ? kTools + (std::min(tool_rows_, 3) - 1) * (kTools - 6) : 0;
    tool_rows_laid_ = tool_rows_;
    view_rect_ = {files_rect_.w, kHeader, across, std::max(1, bottom - kHeader - strip - tools)};
    strip_rect_ = {files_rect_.w, bottom - tools - strip, view_rect_.w, strip};
    tools_rect_ = {files_rect_.w, bottom - tools, view_rect_.w, tools};

    const auto button = [&](const char* label, std::function<void()> run, bool enabled = true, bool active = false) {
        toolbar_.push_back({label, {}, enabled, active, std::move(run)});
    };
    const auto open_panel = [&](const char* label, auto build, bool enabled = true) {
        button(label, [this, label, build] { toggle_panel(label, build); }, enabled, !panels_.empty() && panels_.front().title == label);
    };
    toolbar_.clear();
    button("Back", [this] { go_back(); }, can_go_back());
    button(files_shown_ ? "Files <" : "Files >", [this] {
        files_shown_ = !files_shown_;
        store("files.shown", files_shown_ ? "1" : "0");
        layout();
        frame_dirty_ = dirty_ = true;
    }, list_owner_ != nullptr);
    button("Open", [this] { run_companion(kOpenFile); });
    open_panel("Library", [this] { return library_rows(); });
    open_panel("Model", [this] { return model_rows(); }, session_ != nullptr);
    open_panel("Scene", [this] { return scene_rows(); });
    open_panel("Inspect", [this] { return inspect_rows(); }, session_ != nullptr);
    open_panel("Camera", [this] { return camera_rows(); }, session_ != nullptr);
    open_panel("Textures", [this] { return texture_rows(); }, session_ != nullptr && !picture_);
    open_panel("Settings", [this] { return settings_rows(); });
    open_panel("Info", [this] { return info_rows(); }, session_ != nullptr);
    int x = 8;
    for (Button& b : toolbar_) {
        const int w = text_width(b.label) + 20;
        b.rect = {x, 6, w, kHeader - 12};
        x += w + 6;
    }
    if (before.w != view_rect_.w || before.h != view_rect_.h) frame_dirty_ = true;
    dirty_ = true;
}

void App::draw_view() {
    if (session_ && !picture_ && frame_dirty_ && !recording_) ask_frame();
    if (painter_.busy()) {
        // The view stays as it is: what lies over it is asked of the session, which is at work.
        half_drawn_ = true;
        if (view_rect_ == view_drawn_) return;
        canvas_.fill(view_rect_, kView);
        canvas_.clip(view_rect_);
        if (!frame_.rgba.empty()) canvas_.picture(view_rect_, frame_.width, frame_.height, frame_.rgba.data());
        canvas_.unclip();
        view_drawn_ = view_rect_;
        return;
    }
    view_drawn_ = view_rect_;
    canvas_.fill(view_rect_, kView);
    canvas_.clip(view_rect_);
    if (!session_) {
        const std::string text = take(dmc_welcome_text(DMC_READER_VERSION, take(dmc_build_identity()).c_str()));
        const auto lines = wrap(text, static_cast<std::size_t>(std::max(20, (view_rect_.w - 40) / kGlyphWidth)));
        int y = view_rect_.y + 24;
        for (const std::string& line : lines) {
            canvas_.text(view_rect_.x + 20, y, line, y < view_rect_.y + 40 ? kAccent : kText, view_rect_.w - 40);
            y += 16;
        }
        canvas_.text(view_rect_.x + 20, y + 16, "Open a file, or drop one here.", kAccent);
    } else if (picture_) {
        float size[4], at[4]{};
        picture_size(size);
        dmc_picture_place(&picture_view_, size, at);
        canvas_.picture({view_rect_.x + static_cast<int>(std::lround(at[0])), view_rect_.y + static_cast<int>(std::lround(at[1])),
                         static_cast<int>(std::lround(at[2])), static_cast<int>(std::lround(at[3]))},
                        picture_->width, picture_->height, picture_->rgba.data(), true);
    } else {
        if (!frame_.rgba.empty()) {
            canvas_.picture(recording_ ? fit(view_rect_, frame_.width, frame_.height) : view_rect_, frame_.width, frame_.height, frame_.rgba.data());
            draw_overlays();
        } else {
            canvas_.text_centred(view_rect_, children_.empty() ? "Nothing to draw in this file: see Info." : "Pick one of its files on the left.", kDim);
        }
    }
    canvas_.unclip();
}

// A frame that is done at once is shown at once; for a longer one the window
// does not wait, it comes with a later tick.
void App::ask_frame() {
    int width = 0, height = 0;
    frame_size(&width, &height);
    const bool aside = host_.draws_aside() && !draw_here_;
    if (!aside) {
        painter_.finish();
    } else if (painter_.busy()) {
        frame_wanted_ = true;
        return;
    }
    painter_.ask(session_, width, height, frame_view());
    (void)painter_.take(aside ? std::chrono::milliseconds{8} : std::chrono::hours{1}, &frame_.width, &frame_.height, &frame_.rgba, &frame_result_);
}

void App::draw_overlays() {
    int width = 0, height = 0;
    frame_size(&width, &height);
    const float sx = static_cast<float>(view_rect_.w) / static_cast<float>(width), sy = static_cast<float>(view_rect_.h) / static_cast<float>(height);
    const auto px = [&](float x) { return view_rect_.x + static_cast<int>(x * sx); };
    const auto py = [&](float y) { return view_rect_.y + static_cast<int>(y * sy); };
    shown_dials_.clear();
    if (dmc_camera_mode()) {
        dmc_finder finder = dmc_viewfinder(session_.get(), width, height, view_.zoom, recording_, recording_ ? video_frames_ / std::max(1, video_fps_) : 0);
        if (finder.shown) {
            const Rect frame{px(finder.frame[0]), py(finder.frame[1]), static_cast<int>(finder.frame[2] * sx), static_cast<int>(finder.frame[3] * sy)};
            for (std::size_t i = 0; i < finder.line_count; ++i) {
                const float* l = finder.lines + i * 4;
                canvas_.line(px(l[0]), py(l[1]), px(l[2]), py(l[3]), 0x6A7080);
            }
            canvas_.outline(frame, 0xC49A45);
            const std::string status = copy(finder.status);
            const int wide = text_width(status) + 12;
            canvas_.fill({frame.x + 8, frame.y + frame.h - 26, wide, 20}, 0x14141C);
            canvas_.text(frame.x + 14, frame.y + frame.h - 22, status, 0xFFCC44);
        }
        dmc_finder_free(&finder);
        if (dmc_camera_dials* dials = dmc_camera_dials_list()) {
            int x = view_rect_.x + 8;
            for (std::size_t i = 0; i < dmc_camera_dials_count(dials); ++i) {
                const dmc_camera_dial* dial = dmc_camera_dials_at(dials, i);
                const std::string label = copy(dial->title) + " " + copy(dial->value);
                const Rect r{x, view_rect_.y + 8, text_width(label) + 14, 24};
                canvas_.fill(r, 0x20202E);
                canvas_.outline(r, kEdge);
                canvas_.text(r.x + 7, r.y + 6, label, kText);
                shown_dials_.emplace_back(r, dial->key);
                x += r.w + 6;
            }
            dmc_camera_dials_free(dials);
        }
    }
    dmc_subtitle subtitle{};
    if (std::isfinite(view_.motion_frame) && dmc_cutscene_subtitle(session_.get(), &subtitle)) {
        int y = view_rect_.y + static_cast<int>(subtitle.top * static_cast<float>(view_rect_.h));
        const auto rgb = [](const std::uint8_t* c) { return (std::uint32_t{c[0]} << 16U) | (std::uint32_t{c[1]} << 8U) | c[2]; };
        std::istringstream lines(copy(subtitle.text));
        for (std::string line; std::getline(lines, line); y += 16) {
            const int x = view_rect_.x + static_cast<int>(subtitle.centre_x * static_cast<float>(view_rect_.w)) - text_width(line) / 2;
            for (const auto& [dx, dy] : {std::pair{-1, 0}, {1, 0}, {0, -1}, {0, 1}}) canvas_.text(x + dx, y + dy, line, rgb(subtitle.back));
            canvas_.text(x, y, line, rgb(subtitle.front));
        }
        dmc_subtitle_free(&subtitle);
    }
    std::string badge = recording_ ? "REC " + std::to_string(video_frames_) : flying_ ? "FLY" : "";
    if (!badge.empty()) {
        const Rect r{view_rect_.x + view_rect_.w - text_width(badge) - 22, view_rect_.y + 8, text_width(badge) + 14, 24};
        canvas_.fill(r, recording_ ? kBad : kActive);
        canvas_.text(r.x + 7, r.y + 6, badge, kText);
    }
}

void App::draw_files() {
    shown_files_.clear();
    if (files_rect_.w == 0 || !list_owner_) return;
    canvas_.fill(files_rect_, kBar);
    canvas_.clip(files_rect_);
    constexpr int tile = 46;
    const int most = std::max(0, static_cast<int>(children_.size()) * tile - files_rect_.h);
    files_scroll_ = std::clamp(files_scroll_, 0, most);
    int decoded = painter_.busy() ? 4 : 0;  // a thumbnail waits for the session
    for (std::size_t i = static_cast<std::size_t>(files_scroll_ / tile); i < children_.size(); ++i) {
        const Rect r{files_rect_.x + 4, files_rect_.y + static_cast<int>(i) * tile - files_scroll_ + 2, files_rect_.w - 8, tile - 4};
        if (r.y >= files_rect_.y + files_rect_.h) break;
        const bool chosen = selected_child_ == static_cast<int>(i);
        canvas_.fill(r, chosen ? kActive : r.contains(hover_x_, hover_y_) ? kHover : kButton);
        auto at = thumbnails_.find(i);
        // A few thumbnails per frame: a long archive appears at once.
        if (at == thumbnails_.end() && decoded < 4) {
            ++decoded;
            std::shared_ptr<RgbaPicture> thumb;
            int width = 0, height = 0;
            if (dmc_child_preview_size(list_owner_.get(), i, &width, &height) && width > 0 && height > 0) {
                thumb = std::make_shared<RgbaPicture>(RgbaPicture{width, height, std::vector<std::uint8_t>(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4U)});
                if (!dmc_child_preview(list_owner_.get(), i, thumb->rgba.data(), thumb->rgba.size())) thumb.reset();
            }
            at = thumbnails_.emplace(i, std::move(thumb)).first;
        }
        int text_x = r.x + 8;
        if (at != thumbnails_.end() && at->second) {
            const Rect box{r.x + 3, r.y + 3, 36, 36};
            canvas_.picture(fit(box, at->second->width, at->second->height), at->second->width, at->second->height, at->second->rgba.data(), true);
            text_x = r.x + 46;
        } else if (at == thumbnails_.end()) {
            dirty_ = true;
        }
        const auto lines = wrap(children_[i], static_cast<std::size_t>(std::max(4, (r.x + r.w - text_x - 4) / kGlyphWidth)));
        for (std::size_t l = 0; l < lines.size() && l < 2; ++l) canvas_.text(text_x, r.y + 7 + static_cast<int>(l) * 15, lines[l], chosen ? kAccent : kText, r.x + r.w - text_x - 4);
        shown_files_.emplace_back(r, i);
    }
    canvas_.unclip();
    canvas_.fill({files_rect_.w - 1, files_rect_.y, 1, files_rect_.h}, kEdge);
}

void App::draw_strip() {
    shown_cards_.clear();
    shown_scripts_.clear();
    if (strip_rect_.h == 0) return;
    canvas_.fill(strip_rect_, kBar);
    canvas_.clip(strip_rect_);
    constexpr int wide = 118;
    strip_scroll_ = std::clamp(strip_scroll_, 0, std::max(0, static_cast<int>(cards_.size()) * wide - strip_rect_.w));
    for (std::size_t i = static_cast<std::size_t>(strip_scroll_ / wide); i < cards_.size(); ++i) {
        const Rect r{strip_rect_.x + static_cast<int>(i) * wide - strip_scroll_ + 2, strip_rect_.y + 4, wide - 4, 32};
        if (r.x >= strip_rect_.x + strip_rect_.w) break;
        const bool active = active_card_ == static_cast<int>(i);
        canvas_.fill(r, active ? kActive : r.contains(hover_x_, hover_y_) ? kHover : kButton);
        if (cards_[i].separator) canvas_.fill({r.x - 2, r.y, 2, r.h}, kAccent);
        canvas_.text(r.x + 5, r.y + 3, cards_[i].name, active ? kAccent : kText, r.w - 8, cards_[i].name.starts_with("slot_"));
        canvas_.text(r.x + 5, r.y + 17, cards_[i].scripts.empty() ? cards_[i].kind : std::to_string(cards_[i].scripts.size()) + " scripts", kDim, r.w - 8);
        shown_cards_.emplace_back(r, i);
    }
    // Under the cards: the played motion's position, and its scripts.
    const Rect bar{strip_rect_.x, strip_rect_.y + 39, strip_rect_.w, kStrip - 39};
    int x = bar.x + 6;
    if (has_motion()) {
        char text[96];
        std::snprintf(text, sizeof text, "%s %.0f / %.0f", clock_.playing ? "playing" : "paused", static_cast<double>(clock_.frame), static_cast<double>(clock_.end));
        x = canvas_.text(x, bar.y + 3, text, kDim) + 12;
        if (clock_.end > 0.0F)
            canvas_.fill({bar.x, bar.y + bar.h - 2, static_cast<int>(static_cast<float>(bar.w) * std::clamp(clock_.frame / clock_.end, 0.0F, 1.0F)), 2}, kAccent);
    }
    if (active_card_ >= 0 && static_cast<std::size_t>(active_card_) < cards_.size())
        for (const ScriptButton& script : cards_[static_cast<std::size_t>(active_card_)].scripts) {
            const Rect r{x, bar.y, text_width(script.label) + 12, bar.h - 3};
            if (r.x + r.w > bar.x + bar.w) break;
            canvas_.fill(r, r.contains(hover_x_, hover_y_) ? kHover : kButton);
            canvas_.text(r.x + 6, r.y + 2, script.label, kText);
            shown_scripts_.emplace_back(r, script.script);
            x += r.w + 4;
        }
    canvas_.unclip();
}

void App::draw_panel() {
    shown_rows_.clear();
    if (panels_.empty()) return;
    Panel& panel = panels_.back();
    canvas_.fill(panel_rect_, kBar);
    canvas_.fill({panel_rect_.x, panel_rect_.y, 1, panel_rect_.h}, kEdge);
    const Rect head{panel_rect_.x + 1, panel_rect_.y, panel_rect_.w - 1, 30};
    canvas_.fill(head, kButton);
    int x = head.x + 10;
    panel_back_ = {};
    if (panels_.size() > 1) {
        panel_back_ = {head.x, head.y, 34, head.h};
        canvas_.text(head.x + 10, head.y + 9, "<-", kAccent);
        x += 28;
    }
    canvas_.text(x, head.y + 9, panel.title, kAccent, panel_rect_.x + panel_rect_.w - x - 34);
    panel_close_ = {head.x + head.w - 30, head.y, 30, head.h};
    canvas_.text(panel_close_.x + 11, head.y + 9, "x", kDim);

    const Rect body{head.x, head.y + head.h, head.w, panel_rect_.h - head.h};
    canvas_.clip(body);
    if (!painter_.busy() || panel_known_ != panel.title) panel_known_rows_ = panel.build();
    panel_known_ = panel.title;
    const std::vector<Row>& rows = panel_known_rows_;
    const auto tall = [this](const Row& row) {
        return row.kind == Row::Kind::Code ? std::max(120, std::min(panel_rect_.w - 24, 300)) : row.kind == Row::Kind::Picture ? 58 : row.kind == Row::Kind::Note ? 15 : row.kind == Row::Kind::Heading ? 26 : kRow + 2;
    };
    int total = 12;
    for (const Row& row : rows) total += tall(row);
    panel.scroll = std::clamp(panel.scroll, 0, std::max(0, total - body.h));
    int y = body.y + 6 - panel.scroll;
    for (const Row& row : rows) {
        const int h = tall(row);
        const Rect r{body.x + 6, y, body.w - 16, h - 2};
        y += h;
        if (r.y + r.h < body.y || r.y > body.y + body.h) continue;
        if (row.kind == Row::Kind::Code) {
            if (row.picture) canvas_.picture(fit(r, row.picture->width, row.picture->height), row.picture->width, row.picture->height, row.picture->rgba.data());
            continue;
        }
        if (row.kind == Row::Kind::Note) {
            canvas_.text(r.x + 4, r.y, row.label, row.colour != 0 ? row.colour : kDim, r.w - 6);
            continue;
        }
        if (row.kind == Row::Kind::Heading) {
            canvas_.text(r.x + 2, r.y + 9, row.label, row.colour != 0 ? row.colour : kAccent, r.w - 4);
            continue;
        }
        canvas_.fill(r, row.enabled && r.contains(hover_x_, hover_y_) ? kHover : kButton);
        if (row.checked) canvas_.fill({r.x, r.y, 3, r.h}, kAccent);
        int left = r.x + 9, right = r.x + r.w - 6;
        if (row.remove) {
            canvas_.text(right - 8, r.y + (r.h - 12) / 2, "x", kBad);
            right -= 22;
        }
        if (row.picture) {
            canvas_.picture(fit({r.x + 6, r.y + 3, 50, 50}, row.picture->width, row.picture->height), row.picture->width, row.picture->height, row.picture->rgba.data(), true);
            left += 58;
        }
        const std::uint32_t colour = !row.enabled ? kOff : row.checked ? kAccent : kText;
        const std::uint32_t detail_colour = row.colour != 0 ? row.colour : kDim;
        if (row.kind == Row::Kind::Picture) {
            canvas_.text(left, r.y + 12, row.label, colour, right - left);
            canvas_.text(left, r.y + 30, row.detail, detail_colour, right - left);
        } else {
            const int label_width = std::min(text_width(row.label), right - left);
            canvas_.text(left, r.y + 5, row.label, colour, label_width);
            const int room = right - left - label_width - 12;
            if (!row.detail.empty() && room >= 24) canvas_.text(right - std::min(room / kGlyphWidth * kGlyphWidth, text_width(row.detail)), r.y + 5, row.detail, detail_colour, room);
        }
        shown_rows_.emplace_back(r, row);
    }
    canvas_.unclip();
    if (total > body.h) {
        const int bar = std::max(20, body.h * body.h / total);
        canvas_.fill({body.x + body.w - 6, body.y + (body.h - bar) * panel.scroll / std::max(1, total - body.h), 4, bar}, kEdge);
    }
}

void App::draw_tools() {
    if (tools_rect_.h == 0) return;
    build_tools();
    canvas_.fill(tools_rect_, kBar);
    canvas_.fill({tools_rect_.x, tools_rect_.y, tools_rect_.w, 1}, kEdge);
    canvas_.clip(tools_rect_);
    for (const ToolButton& tool : tools_) {
        const Button& b = tool.button;
        const bool hot = b.rect.contains(hover_x_, hover_y_);
        canvas_.fill(b.rect, b.active ? kActive : hot ? kHover : kButton);
        canvas_.outline(b.rect, b.active || hot ? kAccent : kEdge);
        canvas_.text_centred(b.rect, b.label, b.active ? kAccent : kText);
        // What the button under the pointer does, after the last one.
        const Rect& last = tools_.back().button.rect;
        if (hot) canvas_.text(last.x + last.w + 14, last.y + 8, tool.help + (tool.detail.empty() ? "" : "  (right click: " + tool.detail + ")"), kDim,
                              tools_rect_.x + tools_rect_.w - last.x - last.w - 20);
    }
    canvas_.unclip();
}

void App::draw(bool whole) {
    if (!whole) {
        // The motion went on: the view and the line under it, not the rest of the window.
        draw_view();
        draw_strip();
        draw_message();
        host_.present(canvas_.data(), canvas_.width(), canvas_.height());
        return;
    }
    build_tools();  // another file or the viewfinder: other buttons
    if (tool_rows_ != tool_rows_laid_) layout();
    // The view first: a slow frame must not leave half a window.
    draw_view();
    draw_strip();
    draw_tools();
    draw_files();
    draw_panel();
    canvas_.fill({0, 0, canvas_.width(), kHeader}, kBar);
    canvas_.fill({0, kHeader - 1, canvas_.width(), 1}, kEdge);
    int end = 0;
    for (const Button& b : toolbar_) {
        const bool hot = b.enabled && b.rect.contains(hover_x_, hover_y_);
        canvas_.fill(b.rect, b.active ? kActive : hot ? kHover : kButton);
        canvas_.outline(b.rect, b.active || hot ? kAccent : kEdge);
        canvas_.text_centred(b.rect, b.label, !b.enabled ? kOff : b.active ? kAccent : kText);
        end = b.rect.x + b.rect.w;
    }
    if (session_) {
        canvas_.dot(end + 18, kHeader / 2, 5, health_ >= 2 ? kBad : health_ == 1 ? kWarn : kGood);
        canvas_.text(end + 32, 15, title_, kText, canvas_.width() - end - 40);
    }
    const Rect status{0, canvas_.height() - kStatus, canvas_.width(), kStatus};
    canvas_.fill(status, kBar);
    canvas_.fill({0, status.y, status.w, 1}, kEdge);
    if (session_) {
        std::string line = about_;
        if (list_owner_) line += (line.empty() ? "" : "   ") + std::to_string(children_.size()) + " files";
        if (!room_name_.empty()) line += (line.empty() ? "" : "   ") + std::string{"room "} + room_name_ + (room_shown_ ? "" : " (hidden)");
        canvas_.text(status.x + 8, status.y + 6, line, kText, status.w - 16);
    }
    draw_message();
    host_.present(canvas_.data(), canvas_.width(), canvas_.height());
}

void App::draw_message() {
    if (message_.empty()) return;
    const auto lines = wrap(message_, static_cast<std::size_t>(std::max(20, (view_rect_.w - 48) / kGlyphWidth)));
    const int count = std::min<int>(static_cast<int>(lines.size()), 8);
    int wide = 0;
    for (int i = 0; i < count; ++i) wide = std::max(wide, text_width(lines[static_cast<std::size_t>(i)]));
    const Rect box{view_rect_.x + 12, view_rect_.y + view_rect_.h - count * 16 - 24, wide + 20, count * 16 + 12};
    canvas_.fill(box, 0x181824);
    canvas_.outline(box, kEdge);
    for (int i = 0; i < count; ++i) canvas_.text(box.x + 10, box.y + 7 + i * 16, lines[static_cast<std::size_t>(i)], kText);
}

// ---- Input ------------------------------------------------------------------------

void App::mouse_down(MouseButton button, int x, int y, bool shift, bool control) {
    hover_x_ = x;
    hover_y_ = y;
    dirty_ = true;
    if (tools_rect_.contains(x, y)) {
        for (const ToolButton& tool : tools_)
            if (tool.button.rect.contains(x, y)) {
                const int id = tool.id;
                if (button == MouseButton::Left) run_tool(id);
                else if (button == MouseButton::Right && !tool.detail.empty()) show_tool_detail(id);
                layout();
                return;
            }
        return;
    }
    if (button == MouseButton::Left) {
        // Copies: an action may rebuild the list it was picked from.
        for (const Button& b : toolbar_)
            if (b.rect.contains(x, y)) {
                if (b.enabled) { const auto run = b.run; run(); layout(); }
                return;
            }
        if (!panels_.empty() && panel_rect_.contains(x, y)) {
            if (panel_close_.contains(x, y)) { panels_.clear(); layout(); return; }
            if (panel_back_.contains(x, y)) { panels_.pop_back(); layout(); return; }
            if (y < panel_rect_.y + 30) return;
            for (const auto& [rect, row] : shown_rows_)
                if (rect.contains(x, y)) {
                    const Row chosen = row;
                    if (chosen.remove && x >= rect.x + rect.w - 24) chosen.remove();
                    else if (chosen.run && chosen.enabled) chosen.run();
                    layout();
                    return;
                }
            return;
        }
        for (const auto& [rect, index] : shown_files_)
            if (files_rect_.contains(x, y) && rect.contains(x, y)) { const std::size_t i = index; return open_child(i); }
        for (const auto& [rect, script] : shown_scripts_)
            if (strip_rect_.contains(x, y) && rect.contains(x, y)) { const int s = script; return play_card(static_cast<std::size_t>(active_card_), s); }
        // The line under the cards: to that frame of the motion.
        if (has_motion() && clock_.end > 0.0F && strip_rect_.contains(x, y) && y >= strip_rect_.y + 39)
            return seek_motion(clock_.end * static_cast<float>(x - strip_rect_.x) / static_cast<float>(std::max(1, strip_rect_.w - 1)));
        for (const auto& [rect, index] : shown_cards_)
            if (strip_rect_.contains(x, y) && rect.contains(x, y)) { const std::size_t i = index; return play_card(i, -1); }
        for (const auto& [rect, key] : shown_dials_)
            if (rect.contains(x, y)) {
                const int wanted = key;
                dmc_camera_settings* list = dmc_camera_settings_list();
                for (std::size_t i = 0; list != nullptr && i < dmc_camera_settings_count(list) && i < camera_choices_.size(); ++i)
                    if (const dmc_camera_setting* s = dmc_camera_settings_at(list, i); s->key == wanted && s->option_count > 0) {
                        const int next = (camera_choices_[i] + 1) % static_cast<int>(s->option_count);
                        dmc_camera_settings_free(list);
                        return set_camera_option(i, next);
                    }
                if (list != nullptr) dmc_camera_settings_free(list);
                return;
            }
    }
    if (!view_rect_.contains(x, y) || drag_.down) return;
    drag_ = {};
    drag_.down = true;
    drag_.button = button;
    drag_.pan = button == MouseButton::Middle || (button == MouseButton::Left && shift);
    drag_.twist = button == MouseButton::Right || (button == MouseButton::Left && control);
    drag_.start_x = drag_.x = drag_.sample_x = x;
    drag_.start_y = drag_.y = drag_.sample_y = y;
    spinning_ = false;
}

void App::mouse_moved(int x, int y) {
    hover_x_ = x;
    hover_y_ = y;
    if (!drag_.down || drag_.held) { dirty_ = true; return; }
    if (!drag_.moved && std::abs(x - drag_.start_x) + std::abs(y - drag_.start_y) < 5) return;
    drag_.moved = true;
    const auto dx = static_cast<float>(x - drag_.x), dy = static_cast<float>(y - drag_.y);
    drag_.x = x;
    drag_.y = y;
    if (picture_) {
        float size[4];
        picture_size(size);
        dirty_ |= dmc_picture_move(&picture_view_, dx, dy, size);
        return;
    }
    if (!session_) return;
    if ((drag_.pan || has(kBitUvMapView)) && !dmc_camera_mode()) {
        dmc_view_pan(&view_, dx, dy, view_rect_.w, view_rect_.h);
    } else if (drag_.twist || drag_.pan) {
        // The turn of the pointer around the middle of the view.
        const float cx = static_cast<float>(view_rect_.x) + static_cast<float>(view_rect_.w) / 2.0F;
        const float cy = static_cast<float>(view_rect_.y) + static_cast<float>(view_rect_.h) / 2.0F;
        const float turned = dmc_angle_delta(std::atan2(static_cast<float>(y) - dy - cy, static_cast<float>(x) - dx - cx),
                                             std::atan2(static_cast<float>(y) - cy, static_cast<float>(x) - cx));
        if (dmc_camera_mode()) {
            if (dmc_camera_polarizer_turnable()) dmc_camera_polarizer_turn(turned);
            else dmc_camera_roll(turned);
        } else {
            dmc_view_twist(&view_, turned, !room_name_.empty() && room_shown_);
        }
    } else {
        // Turning a playing cutscene takes the director's camera.
        float taken[3]{};
        if (dmc_camera_follows_cuts(session_.get()) && dmc_cutscene_take_camera(session_.get(), taken)) {
            view_.yaw = taken[0];
            view_.pitch = taken[1];
            view_.zoom = std::clamp(taken[2], DMC_ZOOM_MIN, DMC_ZOOM_MAX);
            view_.pan_x = view_.pan_y = view_.dolly = 0.0F;
        }
        dmc_view_drag(&view_, dx, dy);
    }
    frame_dirty_ = dirty_ = true;
}

void App::mouse_up(MouseButton button, int x, int y) {
    if (!drag_.down || button != drag_.button) return;
    const Drag drag = drag_;
    drag_ = {};
    frame_dirty_ = dirty_ = true;  // the full frame after a fast preview
    if (drag.held) return;
    if (!drag.moved) {
        if (drag.button == MouseButton::Left && !drag.pan && !drag.twist) click(x, y);
    } else if (!drag.pan && !drag.twist && session_ && !picture_ && !flying_) {
        spinning_ = dmc_fling(drag.velocity_x, drag.velocity_y, 1.0F, &spin_);
    }
}

void App::wheel(int x, int y, float steps, bool control) {
    dirty_ = true;
    if (!panels_.empty() && panel_rect_.contains(x, y)) { panels_.back().scroll -= static_cast<int>(steps * 66.0F); return; }
    if (files_rect_.contains(x, y)) { files_scroll_ -= static_cast<int>(steps * 92.0F); return; }
    if (strip_rect_.contains(x, y)) { strip_scroll_ -= static_cast<int>(steps * 118.0F); return; }
    if (!session_ || !view_rect_.contains(x, y)) return;
    if (picture_) {
        float size[4];
        picture_size(size);
        dmc_picture_zoom(&picture_view_, std::pow(1.2F, steps), static_cast<float>(x - view_rect_.x), static_cast<float>(y - view_rect_.y), size);
        return;
    }
    if (control) {
        // Moves the camera itself (Android's hold-and-slide), slower the
        // closer it is to what it looks at.
        float distance = 0.0F, limit = 0.9F;
        if (!dmc_camera_metrics(session_.get(), &distance, &limit)) return;
        view_.dolly = dmc_dolly_step(view_.dolly, steps * 0.05F, limit);
    } else {
        view_.zoom = dmc_pinch_zoom(view_.zoom, std::pow(1.1F, steps));
    }
    frame_dirty_ = true;
}

void App::dropped(const std::vector<fs::path>& paths) {
    if (paths.empty()) return;
    // A picture dropped on the Textures panel goes over that row's texture.
    if (!panels_.empty() && panels_.back().title == "Textures" && panel_rect_.contains(hover_x_, hover_y_) && session_) {
        for (const auto& [rect, row] : shown_rows_) {
            if (!rect.contains(hover_x_, hover_y_) || row.kind != Row::Kind::Picture || !row.label.starts_with("#")) continue;
            const auto slot = static_cast<std::size_t>(std::strtoul(row.label.c_str() + 1, nullptr, 10));
            const auto file = read_source(paths.front());
            if (!file) return say("Could not read the picture.");
            char* text = nullptr;
            dmc_texture_override(session_.get(), slot, file->name.c_str(), file->bytes.data(), file->bytes.size(), &text);
            say(take(text));
            frame_dirty_ = true;
            return;
        }
    }
    open(paths.front());
}

void App::key_down(int key, bool control) {
    dirty_ = true;
    if (key == kKeyF11) return host_.toggle_fullscreen();
    if (key == kKeyEscape) {
        if (!panels_.empty()) { panels_.pop_back(); layout(); }
        else if (flying_) toggle_fly();
        return;
    }
    if (!control && !panels_.empty() && panels_.back().typed) {
        std::string& text = *panels_.back().typed;
        if (key == kKeyEnter) {
            for (const Row& row : panel_rows())
                if (row.run) { row.run(); break; }
        } else if (key == kKeyBackspace) {
            if (!text.empty()) text.pop_back();
        } else if (key >= ' ' && key < 127 && text.size() < 60U) {
            text += static_cast<char>(key);
        }
        if (key != kKeyPageUp && key != kKeyPageDown) {
            if (!panels_.empty() && key != kKeyEnter) panels_.back().scroll = 0;
            return layout();
        }
    }
    if (control) {
        if (key == 'o') return choose_files("Open a game file", false, [this](const auto& p) { open(p.front()); });
        if (key == 'q') return host_.quit();
        return;
    }
    if (flying_ && key != 'f' && (key == 'w' || key == 'a' || key == 's' || key == 'd' || (key >= kKeyLeft && key <= kKeyDown))) {
        held_.insert(key);
        return;
    }
    if (!panels_.empty() && (key == kKeyPageUp || key == kKeyPageDown)) {
        panels_.back().scroll += key == kKeyPageDown ? 300 : -300;
        return;
    }
    const bool scene = session_ && !picture_;
    const auto step = [this](float by) {
        seek_motion(clock_.frame + by);
    };
    switch (key) {
        case 'o': choose_files("Open a game file", false, [this](const auto& p) { open(p.front()); }); break;
        case kKeyBackspace: go_back(); break;
        case 'i': if (session_) toggle_panel("Info", [this] { return info_rows(); }); break;
        case '0': case 'r': reset_view(); break;
        case 'w': press_switch(DMC_TOOL_WIREFRAME); break;
        case 't': press_switch(DMC_TOOL_BONES); break;
        case 'h': if (scene) hitbox_step(dmc_next_hitboxes); break;
        case 'b':
            if (!scene || !has(kBitHitboxes)) break;
            hitbox_step(dmc_toggle_body_collision);
            break;
        case kKeySpace: if (clock_.playing) stop_motion(); else start_motion(); break;
        case '[': step(-1.0F); break;
        case ']': step(1.0F); break;
        case 'm': if (!cards_.empty()) play_card(static_cast<std::size_t>(active_card_ + 1) % cards_.size(), -1); break;
        case 'c': if (variants_.size() > 1) weave(dmc_weave_step(weave_.get(), 1)); break;
        case 'f': if (scene) toggle_fly(); break;
        case 'n': next_spot(); break;
        case 'v': if (scene) toggle_viewfinder(); break;
        case 'p': if (scene) take_photo(false); break;
        case 'k': if (scene && dmc_camera_mode()) { say(take(dmc_camera_focus_lock())); frame_dirty_ = true; } break;
        case ',': case '.':
            if (scene && dmc_camera_mode()) { say(take(dmc_camera_focus_ring(key == ',' ? -1.0F : 1.0F))); frame_dirty_ = true; }
            break;
        case 'l': if (scene) { dmc_camera_level(); frame_dirty_ = true; } break;
        default: break;
    }
    layout();
}

void App::key_up(int key) { held_.erase(key); }

bool App::press(std::string_view label) {
    for (const Button& b : toolbar_)
        if (b.label == label && b.enabled) {
            const auto run = b.run;
            run();
            layout();
            return true;
        }
    return false;
}

bool App::choose(std::string_view label) {
    for (const Row& row : panel_rows())
        if (row.run && row.enabled && row.label == label) {
            row.run();
            layout();
            return true;
        }
    return false;
}

// ---- Time -------------------------------------------------------------------------

bool App::tick(float seconds) {
    seconds = std::clamp(seconds, 0.0F, 0.1F);
    // Time standing still: the window's border is being dragged, and no other tick will come.
    draw_here_ = seconds <= 0.0F;
    if (draw_here_) painter_.finish();
    const bool arrived = painter_.take(std::chrono::milliseconds{0}, &frame_.width, &frame_.height, &frame_.rgba, &frame_result_);
    if (!painter_.busy() && std::exchange(half_drawn_, false)) dirty_ = true;
    const bool asked = frame_dirty_;  // from outside: something was changed, not only played
    bool stepped = arrived;
    if (message_left_ > 0.0F && (message_left_ -= seconds) <= 0.0F) {
        message_.clear();
        dirty_ = true;
    }
    if (drag_.down && !drag_.held) {
        drag_.seconds += seconds;
        drag_.since_sample += seconds;
        if (drag_.since_sample >= 0.015F) {
            drag_.velocity_x = static_cast<float>(drag_.x - drag_.sample_x) / drag_.since_sample;
            drag_.velocity_y = static_cast<float>(drag_.y - drag_.sample_y) / drag_.since_sample;
            drag_.sample_x = drag_.x;
            drag_.sample_y = drag_.y;
            drag_.since_sample = 0.0F;
        }
        if (!drag_.moved && drag_.seconds >= 0.5F && drag_.button == MouseButton::Left && !drag_.pan && !drag_.twist) {
            drag_.held = true;
            hold(drag_.start_x, drag_.start_y);
        }
    }
    if (painter_.busy()) {
        // The session is at work on a frame. The window goes on; the clocks wait for it.
        painted_seconds_ += seconds;
        frame_wanted_ = frame_wanted_ || frame_dirty_;
        frame_dirty_ = false;
        if (!dirty_ && !asked) return false;
        dirty_ = false;
        draw(true);
        return true;
    }
    seconds = std::min(seconds + std::exchange(painted_seconds_, 0.0F), 0.1F);
    if (std::exchange(frame_wanted_, false)) frame_dirty_ = stepped = true;
    if (spinning_ && session_) {
        spinning_ = dmc_spin_step(&view_, &spin_, seconds);
        frame_dirty_ = stepped = true;
    }
    if (flying_ && session_ && !held_.empty()) {
        constexpr float reach = 120.0F;
        const auto axis = [&](int less, int more) { return (held_.contains(more) ? reach : 0.0F) - (held_.contains(less) ? reach : 0.0F); };
        const float mx = axis('a', 'd'), my = axis('w', 's'), lx = axis(kKeyLeft, kKeyRight), ly = axis(kKeyUp, kKeyDown);
        const dmc_fly_step step = dmc_fly_tick(session_.get(), view_.yaw, view_.pitch, mx != 0.0F || my != 0.0F, mx, my, lx != 0.0F || ly != 0.0F, lx, ly, 1.0F, seconds);
        view_.yaw = step.yaw;
        view_.pitch = step.pitch;
        frame_dirty_ = stepped = true;
    }
    if (sound_on() != sound_drawn_) {  // it ended, or began
        sound_drawn_ = sound_on();
        dirty_ = true;
    }
    if (clock_.playing) {
        // Recording: each drawn frame is one of the film, however long it took.
        const int step = dmc_playback_advance(&clock_, recording_ ? 1.0F / static_cast<float>(video_fps_) : seconds, applied_.speed, false);
        view_.motion_frame = clock_.frame;
        if ((step & DMC_PLAYBACK_SOUND_AGAIN) != 0) play_cutscene_sound();
        if ((step & DMC_PLAYBACK_ENDED) != 0) stop_motion();
        frame_dirty_ = stepped = true;
    } else if (session_ && !picture_ && !room_name_.empty() && room_shown_ && (applied_.render_flags & render_flag(RenderFlag::RoomAnimate)) != 0U && dmc_room_animated(session_.get())) {
        frame_dirty_ = stepped = true;
    }
    look_around(seconds);
    phone_clock_ += seconds;
    phone_step();
    if (photo_) {
        photo_step(seconds);
    }
    if (recording_ && session_) {
        record_frame();
        dirty_ = true;
    }
    if (!dirty_ && !frame_dirty_ && !arrived) return false;
    const bool whole = dirty_ || asked || !stepped;
    dirty_ = false;
    draw(whole);
    frame_dirty_ = false;
    return true;
}

}  // namespace dmc_desktop
