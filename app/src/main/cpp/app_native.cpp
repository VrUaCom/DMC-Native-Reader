#include <new>
#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <mutex>
#include <unordered_set>
#include "dmcresource/picture_view.h"
#include "dmcresource/spider/picture_run.h"
#include "dmcresource/spider/about.h"
#include "dmcresource/spider/blender.h"
#include "dmcresource/spider/headset.h"
#include "dmcresource/spider/phone_camera.h"
#include "dmcresource/spider/playback.h"
#include "dmcresource/spider/touch.h"
#include "dmcresource/spider/view_switches.h"
#include "dmcresource/resource_limits.h"

#include <android/bitmap.h>
#include <android/native_window_jni.h>
#include <jni.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "dmcresource/collision_debug.h"
#include "dmcresource/environment_collision.h"
#include "dmcresource/file_map.h"
#include "dmcresource/flat_view.h"
#include "dmcresource/resource_session.h"
#include "dmcresource/session_lock.h"
#include "dmcresource/stage_room.h"
#include "dmcresource/stage_markers.h"
#include "dmcresource/camera_control.h"
#include "dmcresource/demo_session.h"
#include "dmcresource/spider/collision_report.h"
#include "dmcresource/spider/camera.h"
#include "dmcresource/spider/stage_actions.h"
#include "dmcresource/motion/part_attachment.h"
#include "dmcresource/texture_override.h"
#include "dmcresource/spider/app_info.h"
#include "dmcresource/crash_recorder.h"
#include "dmcresource/text_utf8.h"
#include "dmcresource/spider/viewer_settings.h"
#include "dmcresource/spider/motion_strip.h"
#include "dmcresource/spider/companion_menu.h"
#include "dmcresource/spider/base_rooms.h"
#include "dmcresource/spider/film_sound.h"
#include "dmcresource/spider/game_library.h"
#include "dmcresource/spider/orb_weaver.h"
#include "dmcresource/spider/game_volume.h"
#include "dmcresource/spider/tool_bar.h"
#include "dmcresource/inspection_format.h"
#include "dmcresource/motion/motion_player.h"
#include "dmcresource/motion/enemy_effects.h"
#include "dmcresource/pac_assembly.h"
#include "dmcresource/motion/part_attachment.h"
#include "dmcresource/session_inspection.h"
#include "dmcresource/spider/black_widow.h"
#include "dmcresource/spider/model_placement_actions.h"
#include "dmcresource/spider/session_actions.h"
#include "dmcresource/view_renderer.h"
#include "dmcresource/view_gpu.h"
#include "dmcresource/view_benchmark.h"
#include "dmcresource/frame_profile.h"
#include "android/gles_view_backend.h"

#ifndef DMC_NATIVE_READER_BUILD_SHA
#define DMC_NATIVE_READER_BUILD_SHA "unknown"
#endif

namespace {

constexpr auto kMaxMappedBytes = dmcresource::resource_limits::kMaxResourceBytes;

// Every string the core hands to Java: JNI takes UTF-8 only and, in a
// debuggable build, stops the app on anything else. File names and strings
// read from game files can hold any bytes; those become '?'.
jstring new_utf(JNIEnv* env, const char* text) noexcept {
    if (text == nullptr) return env->NewStringUTF("");
    try {
        if (dmcresource::text::is_utf8(text)) return env->NewStringUTF(text);
        return env->NewStringUTF(dmcresource::text::as_utf8(text).c_str());
    } catch (...) { return env->NewStringUTF(""); }
}

std::string to_utf8(JNIEnv* env, jstring value) {
    if (value == nullptr) return {};
    const char* raw = env->GetStringUTFChars(value, nullptr);
    if (raw == nullptr) return {};
    try {
        std::string out(raw);
        env->ReleaseStringUTFChars(value, raw);
        return out;
    } catch (...) {
        env->ReleaseStringUTFChars(value, raw);
        throw;
    }
}

class ReadOnlyMap {
public:
    explicit ReadOnlyMap(int fd) {
        struct stat st {};
        if (fd < 0 || fstat(fd, &st) != 0 || st.st_size < 0) return;
        const auto size64 = static_cast<std::uint64_t>(st.st_size);
        if (size64 > kMaxMappedBytes) return;
        size_ = static_cast<std::size_t>(size64);
        if (size_ == 0) {
            valid_ = true;
            return;
        }
        void* p = mmap(nullptr, size_, PROT_READ, MAP_PRIVATE, fd, 0);
        if (p == MAP_FAILED) {
            size_ = 0;
            return;
        }
        data_ = static_cast<const std::uint8_t*>(p);
        valid_ = true;
    }

    ~ReadOnlyMap() {
        if (data_ != nullptr && size_ != 0) {
            munmap(const_cast<std::uint8_t*>(data_), size_);
        }
    }

    bool valid() const noexcept { return valid_; }
    const std::uint8_t* data() const noexcept { return data_; }
    std::size_t size() const noexcept { return size_; }

private:
    const std::uint8_t* data_{};
    std::size_t size_{};
    bool valid_{};
};

using dmcresource::Session;

// Sessions are rendered on a worker thread while the UI thread opens,
// changes and closes them: every JNI entry that touches a session holds
// this lock, and a handle is only honoured while it is registered (a render
// queued for a session that has since been closed finds nothing).
using dmcresource::session_mutex;  // shared with the C API (session_lock.h)

std::unordered_set<Session*>& live_sessions() noexcept {
    static std::unordered_set<Session*> live;
    return live;
}

using dmcresource::SessionLock;

// Fly camera of the view (stages, collision views): set from the UI thread,
// read by every frame, pick and benchmark so they all see the same camera.
// The camera state (fly eye, orbit pivot) is the core's (camera_control.h).
dmcresource::ViewControls view_controls(float pan_x, float pan_y, float room_yaw, jboolean follow, float dolly) {
    dmcresource::ViewControls controls{pan_x, pan_y, room_yaw, follow == JNI_TRUE, dolly};
    const auto camera = dmcresource::camera::current();
    controls.fly = camera.fly;
    controls.eye = camera.eye;
    controls.has_pivot = camera.has_pivot;
    controls.pivot = camera.pivot;
    return controls;
}

// The session of a handle. Call it with session_mutex() held for the whole
// use of the session: the render thread draws under that lock, and a
// session changed or read without it races with the frame being drawn.
Session* from_handle(jlong handle) noexcept {
    auto* session = reinterpret_cast<Session*>(static_cast<std::uintptr_t>(handle));
    if (session == nullptr) return nullptr;
    const SessionLock lock{session_mutex()};
    return live_sessions().count(session) != 0U ? session : nullptr;
}

jlong to_handle(Session* session) noexcept {
    if (session != nullptr) {
        const SessionLock lock{session_mutex()};
        try {
            live_sessions().insert(session);
        } catch (...) {
            delete session;
            return 0;
        }
    }
    return static_cast<jlong>(reinterpret_cast<std::uintptr_t>(session));
}

bool copy_rgba_to_bitmap(JNIEnv* env,
                         jobject bitmap,
                         std::size_t width,
                         std::size_t height,
                         const std::vector<std::uint8_t>& rgba) noexcept {
    if (env == nullptr || bitmap == nullptr || width == 0U || height == 0U) {
        return false;
    }
    if (width > std::numeric_limits<std::size_t>::max() / 4U) return false;
    const std::size_t row_bytes = width * 4U;
    if (height > std::numeric_limits<std::size_t>::max() / row_bytes) return false;
    if (rgba.size() != row_bytes * height) return false;
    if (width > static_cast<std::size_t>(std::numeric_limits<std::uint32_t>::max()) ||
        height > static_cast<std::size_t>(std::numeric_limits<std::uint32_t>::max())) {
        return false;
    }

    AndroidBitmapInfo info{};
    if (AndroidBitmap_getInfo(env, bitmap, &info) != ANDROID_BITMAP_RESULT_SUCCESS) {
        return false;
    }
    if (info.format != ANDROID_BITMAP_FORMAT_RGBA_8888 ||
        info.width != static_cast<std::uint32_t>(width) ||
        info.height != static_cast<std::uint32_t>(height) ||
        static_cast<std::size_t>(info.stride) < row_bytes) {
        return false;
    }

    void* raw_pixels = nullptr;
    const int lock_result = AndroidBitmap_lockPixels(env, bitmap, &raw_pixels);
    if (lock_result != ANDROID_BITMAP_RESULT_SUCCESS) {
        return false;
    }
    if (raw_pixels == nullptr) {
        (void)AndroidBitmap_unlockPixels(env, bitmap);
        return false;
    }

    auto* destination = static_cast<std::uint8_t*>(raw_pixels);
    for (std::size_t y = 0U; y < height; ++y) {
        std::memcpy(destination + y * static_cast<std::size_t>(info.stride),
                    rgba.data() + y * row_bytes,
                    row_bytes);
    }

    return AndroidBitmap_unlockPixels(env, bitmap) == ANDROID_BITMAP_RESULT_SUCCESS;
}

bool image_to_bitmap(JNIEnv* env,
                     jobject bitmap,
                     const dmcresource::RgbaImage& image) noexcept {
    if (image.width <= 0 || image.height <= 0) return false;
    return copy_rgba_to_bitmap(
        env, bitmap,
        static_cast<std::size_t>(image.width),
        static_cast<std::size_t>(image.height),
        image.pixels);
}

bool preview_to_bitmap(JNIEnv* env,
                       jobject bitmap,
                       const dmcresource::ImagePreview& image) noexcept {
    if (!image.available()) return false;
    return copy_rgba_to_bitmap(
        env, bitmap,
        static_cast<std::size_t>(image.width),
        static_cast<std::size_t>(image.height),
        image.rgba8);
}

}  // namespace

extern "C" JNIEXPORT jlong JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_open(
        JNIEnv* env, jclass, jint fd, jstring filename) {
    if (fd < 0) return 0;
    ReadOnlyMap mapped(fd);
    if (!mapped.valid()) return 0;

    try {
        const auto name = to_utf8(env, filename);
        auto session = dmcresource::open_session(name, mapped.data(), mapped.size());
        dmcresource::spider::actions::receive_file(session.get(), name, mapped.data(), mapped.size());
        return to_handle(session.release());
    } catch (...) { return 0; }
}

// A picked file opened the way the core decides (spider open_resource):
// {Long handle (0 when rejected), Integer OpenedAs, String title,
// Boolean room_effects}. `describe_only`: the file as its description, with
// no format module run (the viewer closed on it the last time).
extern "C" JNIEXPORT jobjectArray JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_openResource(
        JNIEnv* env, jclass, jint fd, jstring filename, jboolean describe_only) {
    if (fd < 0) return nullptr;
    ReadOnlyMap mapped(fd);
    if (!mapped.valid()) return nullptr;
    try {
        const auto name = to_utf8(env, filename);
        // Parsed without the session lock (B7): the open reads only the
        // mapped file and builds a session no one else sees yet; the shared
        // stage and camera state it reads has its own locks. The handle is
        // registered under the lock (to_handle).
        auto opened = describe_only == JNI_TRUE
            ? dmcresource::spider::actions::open_resource_description(name, mapped.data(), mapped.size())
            : dmcresource::spider::actions::open_resource(name, mapped.data(), mapped.size());
        jobjectArray out = env->NewObjectArray(4, env->FindClass("java/lang/Object"), nullptr);
        if (out == nullptr) return nullptr;
        jclass long_class = env->FindClass("java/lang/Long");
        jclass integer_class = env->FindClass("java/lang/Integer");
        jclass boolean_class = env->FindClass("java/lang/Boolean");
        jobject as = env->NewObject(integer_class, env->GetMethodID(integer_class, "<init>", "(I)V"),
                                    static_cast<jint>(opened.as));
        jobject effects = env->NewObject(boolean_class, env->GetMethodID(boolean_class, "<init>", "(Z)V"),
                                         opened.room_effects ? JNI_TRUE : JNI_FALSE);
        jstring title = new_utf(env, opened.title.c_str());
        if (as == nullptr || effects == nullptr || title == nullptr) return nullptr;
        // The session becomes a live handle last, so a failure above frees it.
        const jlong value = opened.session ? to_handle(opened.session.release()) : 0;
        jobject handle = env->NewObject(long_class, env->GetMethodID(long_class, "<init>", "(J)V"), value);
        if (handle == nullptr) {
            const SessionLock lock{session_mutex()};
            if (auto* session = from_handle(value)) {
                live_sessions().erase(session);
                delete session;
            }
            return nullptr;
        }
        env->SetObjectArrayElement(out, 0, handle);
        env->SetObjectArrayElement(out, 1, as);
        env->SetObjectArrayElement(out, 2, title);
        env->SetObjectArrayElement(out, 3, effects);
        return out;
    } catch (...) { return nullptr; }
}

extern "C" JNIEXPORT jlong JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_addModels(
        JNIEnv* env, jclass, jlong base, jstring base_name, jlongArray handles, jobjectArray names, jobjectArray title) {
    const SessionLock jni_lock{session_mutex()};
    if (handles == nullptr || names == nullptr) return 0;
    const jsize count = env->GetArrayLength(handles);
    if (count < 1 || env->GetArrayLength(names) != count) return 0;

    try {
        std::vector<jlong> raw_handles(static_cast<std::size_t>(count));
        env->GetLongArrayRegion(handles, 0, count, raw_handles.data());
        if (env->ExceptionCheck()) return 0;

        std::vector<const Session*> parts;
        std::vector<std::string> part_names;
        parts.reserve(static_cast<std::size_t>(count));
        part_names.reserve(static_cast<std::size_t>(count));
        for (jsize index = 0; index < count; ++index) {
            const Session* part = from_handle(raw_handles[static_cast<std::size_t>(index)]);
            if (part == nullptr) return 0;
            parts.push_back(part);

            jstring value = static_cast<jstring>(env->GetObjectArrayElement(names, index));
            if (env->ExceptionCheck()) return 0;
            part_names.push_back(to_utf8(env, value));
            if (value != nullptr) env->DeleteLocalRef(value);
        }

        auto grown = dmcresource::spider::actions::add_models(from_handle(base), to_utf8(env, base_name), parts, part_names);
        if (grown.session && title != nullptr && env->GetArrayLength(title) > 0)
            env->SetObjectArrayElement(title, 0, new_utf(env, grown.title.c_str()));
        return to_handle(grown.session.release());
    } catch (...) { return 0; }
}

extern "C" JNIEXPORT void JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_close(
        JNIEnv*, jclass, jlong handle) {
    const SessionLock lock{session_mutex()};
    auto* session = from_handle(handle);
    if (session == nullptr) return;
    live_sessions().erase(session);
    delete session;
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_buildIdentity(
        JNIEnv* env, jclass) {
    return new_utf(env, DMC_NATIVE_READER_BUILD_SHA);
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_diagnostics(
        JNIEnv* env, jclass, jlong handle) {
    const SessionLock jni_lock{session_mutex()};
    try {
        const auto text =
            dmcresource::describe_session_diagnostics(from_handle(handle));
        return new_utf(env, text.c_str());
    } catch (...) { return new_utf(env, ""); }
}

extern "C" JNIEXPORT jlong JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_blackWidowState(
        JNIEnv*, jclass, jlong handle) {
    const SessionLock jni_lock{session_mutex()};
    try {
        return static_cast<jlong>(black_widow_state(from_handle(handle)));
    } catch (...) { return 0; }
}

extern "C" JNIEXPORT jint JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_compositePartCount(
        JNIEnv*, jclass, jlong handle) {
    const SessionLock jni_lock{session_mutex()};
    try {
        const auto count = dmcresource::session_composite_part_count(from_handle(handle));
        if (count > static_cast<std::size_t>(std::numeric_limits<jint>::max())) return 0;
        return static_cast<jint>(count);
    } catch (...) { return 0; }
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_compositePartName(
        JNIEnv* env, jclass, jlong handle, jint index) {
    const SessionLock jni_lock{session_mutex()};
    try {
        const auto name = dmcresource::session_composite_part_name(from_handle(handle), index);
        return new_utf(env, name.c_str());
    } catch (...) { return new_utf(env, ""); }
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_compositePartState(
        JNIEnv* env, jclass, jlong handle, jint index) {
    const SessionLock jni_lock{session_mutex()};
    try {
        const auto text =
            dmcresource::describe_composite_part_state(from_handle(handle), index);
        return new_utf(env, text.c_str());
    } catch (...) { return new_utf(env, ""); }
}

extern "C" JNIEXPORT jint JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_compositePartNodeCount(
        JNIEnv*, jclass, jlong handle, jint part_index) {
    const SessionLock jni_lock{session_mutex()};
    try {
        const auto count = dmcresource::session_composite_part_node_count(
            from_handle(handle), part_index);
        if (count > static_cast<std::size_t>(std::numeric_limits<jint>::max())) return 0;
        return static_cast<jint>(count);
    } catch (...) { return 0; }
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_compositePartNodeName(
        JNIEnv* env, jclass, jlong handle, jint part_index, jint node_index) {
    const SessionLock jni_lock{session_mutex()};
    try {
        const auto name = dmcresource::session_composite_part_node_name(
            from_handle(handle), part_index, node_index);
        return new_utf(env, name.c_str());
    } catch (...) { return new_utf(env, ""); }
}

extern "C" JNIEXPORT jint JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_compositePartDefaultAttachmentSelector(
        JNIEnv*, jclass, jlong handle, jint part_index) {
    const SessionLock jni_lock{session_mutex()};
    try {
        const auto selector =
            dmcresource::session_composite_part_default_attachment_selector(
                from_handle(handle), part_index);
        if (!selector ||
            *selector > static_cast<std::uint32_t>(std::numeric_limits<jint>::max())) {
            return -1;
        }
        return static_cast<jint>(*selector);
    } catch (...) { return -1; }
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_attachModPartToHostJoint(
        JNIEnv* env, jclass, jlong handle, jint host_part_index,
        jint child_part_index, jint host_joint_index) {
    const SessionLock jni_lock{session_mutex()};
    if (host_part_index < 0 || child_part_index < 0 || host_joint_index < 0) {
        return new_utf(env, "invalid-part-index");
    }
    const auto result = dmcresource::spider::actions::attach_mod_part_to_host_joint(
        from_handle(handle),
        static_cast<std::size_t>(host_part_index),
        static_cast<std::size_t>(child_part_index),
        static_cast<std::uint32_t>(host_joint_index));
    return new_utf(env, dmcresource::composite_placement::to_string(result.status));
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_resetModPartPlacement(
        JNIEnv* env, jclass, jlong handle, jint child_part_index) {
    const SessionLock jni_lock{session_mutex()};
    if (child_part_index < 0) return new_utf(env, "invalid-part-index");
    const auto result = dmcresource::spider::actions::reset_mod_part_placement(
        from_handle(handle), static_cast<std::size_t>(child_part_index));
    return new_utf(env, dmcresource::composite_placement::to_string(result.status));
}

extern "C" JNIEXPORT jint JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_imagePreviewWidth(
        JNIEnv*, jclass, jlong handle) {
    const SessionLock jni_lock{session_mutex()};
    const Session* session = from_handle(handle);
    const auto* preview = dmcresource::session_active_preview(session);
    if (preview == nullptr || !preview->available() ||
        preview->width > static_cast<std::uint32_t>(
            std::numeric_limits<jint>::max())) {
        return 0;
    }
    return static_cast<jint>(preview->width);
}

extern "C" JNIEXPORT jint JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_imagePreviewHeight(
        JNIEnv*, jclass, jlong handle) {
    const SessionLock jni_lock{session_mutex()};
    const Session* session = from_handle(handle);
    const auto* preview = dmcresource::session_active_preview(session);
    if (preview == nullptr || !preview->available() ||
        preview->height > static_cast<std::uint32_t>(
            std::numeric_limits<jint>::max())) {
        return 0;
    }
    return static_cast<jint>(preview->height);
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_imagePreview(
        JNIEnv* env, jclass, jlong handle, jobject target) {
    const SessionLock jni_lock{session_mutex()};
    const Session* session = from_handle(handle);
    const auto* preview = dmcresource::session_active_preview(session);
    if (preview == nullptr) return JNI_FALSE;
    return preview_to_bitmap(env, target, *preview)
        ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_hasDualPreview(
        JNIEnv*, jclass, jlong handle) {
    const SessionLock jni_lock{session_mutex()};
    return dmcresource::session_has_dual_preview(from_handle(handle))
        ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_infoPreviewActive(
        JNIEnv*, jclass, jlong handle) {
    const SessionLock jni_lock{session_mutex()};
    return dmcresource::session_info_preview_active(from_handle(handle))
        ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_setInfoPreviewActive(
        JNIEnv*, jclass, jlong handle, jboolean active) {
    const SessionLock jni_lock{session_mutex()};
    return dmcresource::session_set_info_preview(
        from_handle(handle), active == JNI_TRUE)
        ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_attachPtx(
        JNIEnv* env, jclass, jlong handle, jint fd, jstring filename) {
    const SessionLock jni_lock{session_mutex()};
    Session* session = from_handle(handle);
    if (session == nullptr || fd < 0) return JNI_FALSE;

    try {
        ReadOnlyMap mapped(fd);
        if (!mapped.valid()) {
            session->texture_attachment_detail =
                "PTX companion rejected: could not map selected file";
            return JNI_FALSE;
        }

        const auto name = to_utf8(env, filename);
        if (!dmcresource::spider::actions::attach_ptx(session, name, mapped.data(), mapped.size())) return JNI_FALSE;
        dmcresource::spider::actions::receive_textures(session, -1, name, mapped.data(), mapped.size());
        return JNI_TRUE;
    } catch (...) { return JNI_FALSE; }
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_attachPtxToPart(
        JNIEnv* env, jclass, jlong handle, jint part_index,
        jint fd, jstring filename) {
    const SessionLock jni_lock{session_mutex()};
    Session* session = from_handle(handle);
    if (session == nullptr || fd < 0) return JNI_FALSE;

    try {
        ReadOnlyMap mapped(fd);
        if (!mapped.valid()) {
            session->texture_attachment_detail =
                "PTX companion rejected: could not map selected file";
            return JNI_FALSE;
        }

        const auto name = to_utf8(env, filename);
        if (!dmcresource::spider::actions::attach_ptx_to_part(session, part_index, name, mapped.data(), mapped.size())) return JNI_FALSE;
        dmcresource::spider::actions::receive_textures(session, part_index, name, mapped.data(), mapped.size());
        return JNI_TRUE;
    } catch (...) { return JNI_FALSE; }
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_textureAttachmentInfo(
        JNIEnv* env, jclass, jlong handle) {
    const SessionLock jni_lock{session_mutex()};
    const Session* session = from_handle(handle);
    if (session == nullptr) return new_utf(env, "");
    return new_utf(env, session->texture_attachment_detail.c_str());
}

extern "C" JNIEXPORT jint JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_childResourceCount(
        JNIEnv*, jclass, jlong handle) {
    const SessionLock jni_lock{session_mutex()};
    try {
        const Session* session = from_handle(handle);
        if (session == nullptr ||
            dmcresource::session_child_count(session) > static_cast<std::size_t>(
                std::numeric_limits<jint>::max())) {
            return 0;
        }
        return static_cast<jint>(dmcresource::session_child_count(session));
    } catch (...) { return 0; }
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_childResourceTitle(
        JNIEnv* env, jclass, jlong handle, jint index) {
    const SessionLock jni_lock{session_mutex()};
    try {
        const auto title = dmcresource::session_child_title(from_handle(handle), index);
        return new_utf(env, title.c_str());
    } catch (...) { return new_utf(env, ""); }
}

extern "C" JNIEXPORT jint JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_childResourcePreviewWidth(
        JNIEnv*, jclass, jlong handle, jint index) {
    const SessionLock jni_lock{session_mutex()};
    try {
        const auto [w, h] = dmcresource::session_child_preview_size(from_handle(handle), index);
        (void)h;
        return w <= static_cast<std::uint32_t>(std::numeric_limits<jint>::max())
            ? static_cast<jint>(w) : 0;
    } catch (...) { return 0; }
}

extern "C" JNIEXPORT jint JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_childResourcePreviewHeight(
        JNIEnv*, jclass, jlong handle, jint index) {
    const SessionLock jni_lock{session_mutex()};
    try {
        const auto [w, h] = dmcresource::session_child_preview_size(from_handle(handle), index);
        (void)w;
        return h <= static_cast<std::uint32_t>(std::numeric_limits<jint>::max())
            ? static_cast<jint>(h) : 0;
    } catch (...) { return 0; }
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_childResourcePreview(
        JNIEnv* env, jclass, jlong handle, jint index, jobject target) {
    const SessionLock jni_lock{session_mutex()};
    try {
        dmcresource::ImagePreview scratch;
        const auto* image = dmcresource::session_child_preview(
            from_handle(handle), index, &scratch);
        return image != nullptr && preview_to_bitmap(env, target, *image)
            ? JNI_TRUE : JNI_FALSE;
    } catch (...) { return JNI_FALSE; }
}

extern "C" JNIEXPORT jlong JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_openChild(
        JNIEnv*, jclass, jlong handle, jint index) {
    const SessionLock jni_lock{session_mutex()};
    try {
        return to_handle(dmcresource::open_session_child(from_handle(handle), index).release());
    } catch (...) { return 0; }
}

extern "C" JNIEXPORT jlong JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_openUvGallery(
        JNIEnv*, jclass, jlong handle) {
    const SessionLock jni_lock{session_mutex()};
    try {
        return to_handle(dmcresource::open_uv_gallery(from_handle(handle)).release());
    } catch (...) { return 0; }
}

// Worker-thread frame: optionally pose the bound MOT at `motion_frame`
// (NaN: leave the pose), render with the gesture controls and write RGBA8
// rows into a direct ByteBuffer of width * height * 4 bytes. Returns 0 on
// failure, 1 on success, 2 when the motion could not be posed.
extern "C" JNIEXPORT jint JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_renderToBuffer(
        JNIEnv* env, jclass, jlong handle, jint requested_width,
        jint requested_height, jfloat yaw, jfloat pitch, jfloat zoom,
        jint render_flags, jfloat pan_x, jfloat pan_y, jfloat room_yaw,
        jboolean follow, jfloat dolly, jfloat motion_frame, jobject buffer) {
    const SessionLock jni_lock{session_mutex()};
    Session* session = from_handle(handle);
    if (session == nullptr || buffer == nullptr) return 0;
    try {
        namespace profile = dmcresource::frame_profile;
        jint status = 1;
        {
            const profile::Scope timed{profile::Stage::Pose};
            if (std::isfinite(motion_frame) && !dmcresource::motion::apply_motion_frame(session, motion_frame)) {
                status = 2;
            }
        }
        auto controls = view_controls(pan_x, pan_y, room_yaw, follow, dolly);
        controls.present = true;  // the view's own frame: it may go straight to the window
        // The viewfinder, when it is on, shows the lens and the look.
        const auto image = dmcresource::spider::camera::render_view_frame(
            session, requested_width, requested_height, yaw, pitch, zoom,
            static_cast<std::uint32_t>(render_flags), controls);
        if (image.width != requested_width || image.height != requested_height) return 0;
        // Shown on the window already (status bit 4): nothing to copy.
        if (image.pixels.empty()) {
            profile::frame_done();
            return status | 4;
        }
        auto* out = static_cast<std::uint8_t*>(env->GetDirectBufferAddress(buffer));
        const auto capacity = env->GetDirectBufferCapacity(buffer);
        if (out == nullptr || capacity < 0 ||
            static_cast<std::size_t>(capacity) < image.pixels.size()) {
            return 0;
        }
        {
            const profile::Scope timed{profile::Stage::CopyOut};
            std::memcpy(out, image.pixels.data(), image.pixels.size());
        }
        profile::frame_done();
        return status;
    } catch (...) { return 0; }
}

// The photo and video camera (core spider/camera.h). Settings: one row per
// setting, "id\tsection\tlabel\thint\tstart\toption\toption...".
extern "C" JNIEXPORT jobjectArray JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_cameraSettings(JNIEnv* env, jclass) {
    try {
        const auto& list = dmcresource::spider::camera::settings();
        jobjectArray out = env->NewObjectArray(static_cast<jsize>(list.size()), env->FindClass("java/lang/String"), nullptr);
        if (out == nullptr) return nullptr;
        for (std::size_t i = 0; i < list.size(); ++i) {
            const auto& s = list[i];
            std::string row = s.id + "\t" + s.section + "\t" + s.label + "\t" + s.hint + "\t" + std::to_string(s.start);
            for (const auto& option : s.options) row += "\t" + option;
            jstring text = new_utf(env, row.c_str());
            env->SetObjectArrayElement(out, static_cast<jsize>(i), text);
            env->DeleteLocalRef(text);
        }
        return out;
    } catch (...) { return nullptr; }
}

// The chosen option of every setting, in cameraSettings() order.
extern "C" JNIEXPORT void JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_setCameraChoices(JNIEnv* env, jclass, jintArray choices) {
    try {
        std::vector<int> values;
        if (choices != nullptr) {
            const jsize n = env->GetArrayLength(choices);
            values.resize(static_cast<std::size_t>(n));
            env->GetIntArrayRegion(choices, 0, n, reinterpret_cast<jint*>(values.data()));
        }
        dmcresource::spider::camera::set_choices(values);
    } catch (...) {}
}

// A picture (kind 0) or a video (1) of a view of that size: {width, height,
// format, quality / bits per second, fps, key frame ms, limit s, timer s,
// burst, subtitles}.
extern "C" JNIEXPORT jintArray JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_cameraPlan(JNIEnv* env, jclass, jint kind, jint view_width,
                                                         jint view_height) {
    namespace cam = dmcresource::spider::camera;
    const auto p = cam::plan(kind == 1 ? cam::Kind::Video : cam::Kind::Photo, view_width, view_height);
    const jint values[10] = {p.width, p.height, p.format, p.quality, p.fps, p.keyframe_ms,
                             p.limit_seconds, p.timer_seconds, p.burst, p.subtitles ? 1 : 0};
    jintArray out = env->NewIntArray(10);
    if (out != nullptr) env->SetIntArrayRegion(out, 0, 10, values);
    return out;
}

// A picture into a bitmap of cameraPlan's size: the view's camera framed for
// the picture's shape, developed with the settings.
extern "C" JNIEXPORT jboolean JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_renderCapture(
        JNIEnv* env, jclass, jlong handle, jint kind, jint view_width, jint view_height, jfloat yaw,
        jfloat pitch, jfloat zoom, jint render_flags, jfloat pan_x, jfloat pan_y, jfloat room_yaw,
        jboolean follow, jfloat dolly, jfloat motion_frame, jfloat motion_fps, jobject target) {
    namespace cam = dmcresource::spider::camera;
    const SessionLock jni_lock{session_mutex()};
    Session* session = from_handle(handle);
    if (session == nullptr) return JNI_FALSE;
    try {
        // The scene moving while the shutter is open: the playing motion.
        const cam::SceneMotion motion{motion_frame, motion_fps};
        const auto image = cam::render_capture(session, kind == 1 ? cam::Kind::Video : cam::Kind::Photo,
                                               view_width, view_height, yaw, pitch, zoom,
                                               static_cast<std::uint32_t>(render_flags),
                                               view_controls(pan_x, pan_y, room_yaw, follow, dolly), motion);
        return image_to_bitmap(env, target, image) ? JNI_TRUE : JNI_FALSE;
    } catch (...) { return JNI_FALSE; }
}

// A video frame on the render thread, like renderToBuffer at cameraPlan(1)'s
// size; the buffer holds width * height * 4 bytes.
extern "C" JNIEXPORT jint JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_renderVideoFrame(
        JNIEnv* env, jclass, jlong handle, jint view_width, jint view_height, jfloat yaw, jfloat pitch,
        jfloat zoom, jint render_flags, jfloat pan_x, jfloat pan_y, jfloat room_yaw, jboolean follow,
        jfloat dolly, jfloat motion_frame, jobject buffer) {
    namespace cam = dmcresource::spider::camera;
    const SessionLock jni_lock{session_mutex()};
    Session* session = from_handle(handle);
    if (session == nullptr || buffer == nullptr) return 0;
    try {
        jint status = 1;
        if (std::isfinite(motion_frame) && !dmcresource::motion::apply_motion_frame(session, motion_frame)) {
            status = 2;
        }
        const auto p = cam::plan(cam::Kind::Video, view_width, view_height);
        const auto image = cam::render_capture(session, cam::Kind::Video, view_width, view_height, yaw, pitch,
                                               zoom, static_cast<std::uint32_t>(render_flags),
                                               view_controls(pan_x, pan_y, room_yaw, follow, dolly));
        if (image.width != p.width || image.height != p.height) return 0;
        auto* out = static_cast<std::uint8_t*>(env->GetDirectBufferAddress(buffer));
        const auto capacity = env->GetDirectBufferCapacity(buffer);
        if (out == nullptr || capacity < 0 || static_cast<std::size_t>(capacity) < image.pixels.size()) return 0;
        std::memcpy(out, image.pixels.data(), image.pixels.size());
        return status;
    } catch (...) { return 0; }
}

// A RAW picture (DNG) into the open file descriptor fd; `developed`, when not
// null, gets the developed picture (RAW + JPEG; cameraPlan(0)'s size).
extern "C" JNIEXPORT jboolean JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_writeCaptureDng(
        JNIEnv* env, jclass, jlong handle, jint view_width, jint view_height, jfloat yaw, jfloat pitch, jfloat zoom,
        jint render_flags, jfloat pan_x, jfloat pan_y, jfloat room_yaw, jboolean follow, jfloat dolly,
        jfloat motion_frame, jfloat motion_fps, jint fd, jobject developed) {
    namespace cam = dmcresource::spider::camera;
    const SessionLock jni_lock{session_mutex()};
    Session* session = from_handle(handle);
    if (session == nullptr || fd < 0) return JNI_FALSE;
    try {
        dmcresource::RgbaImage image;
        const bool ok = cam::capture_raw(session, view_width, view_height, yaw, pitch, zoom,
                                         static_cast<std::uint32_t>(render_flags),
                                         view_controls(pan_x, pan_y, room_yaw, follow, dolly), fd,
                                         developed != nullptr ? &image : nullptr,
                                         cam::SceneMotion{motion_frame, motion_fps});
        if (!ok) return JNI_FALSE;
        if (developed != nullptr && !image_to_bitmap(env, developed, image)) return JNI_FALSE;
        return JNI_TRUE;
    } catch (...) { return JNI_FALSE; }
}

// Camera mode (the core's setting): the shell swaps its bottom bars for the
// camera's while it is on.
extern "C" JNIEXPORT jboolean JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_cameraMode(JNIEnv*, jclass) {
    return dmcresource::spider::camera::finder_on() ? JNI_TRUE : JNI_FALSE;
}

// What else turning setting `index` to `option` changes: {message,
// "index\toption", ...} (empty: nothing).
extern "C" JNIEXPORT jobjectArray JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_cameraFollowUps(JNIEnv* env, jclass, jint index, jint option) {
    try {
        namespace cam = dmcresource::spider::camera;
        if (index < 0 || index >= static_cast<jint>(cam::Key::Count)) return nullptr;
        const auto follow = cam::follow_up(static_cast<cam::Key>(index), option);
        if (follow.changes.empty()) return nullptr;
        std::vector<std::string> rows{follow.message};
        for (const auto& change : follow.changes) {
            rows.push_back(std::to_string(static_cast<int>(change.key)) + "\t" + std::to_string(change.option));
        }
        jobjectArray out = env->NewObjectArray(static_cast<jsize>(rows.size()), env->FindClass("java/lang/String"), nullptr);
        if (out == nullptr) return nullptr;
        for (std::size_t i = 0; i < rows.size(); ++i) {
            jstring text = new_utf(env, rows[i].c_str());
            env->SetObjectArrayElement(out, static_cast<jsize>(i), text);
            env->DeleteLocalRef(text);
        }
        return out;
    } catch (...) { return nullptr; }
}

// The screen keeps its orientation (the phone aims the camera).
extern "C" JNIEXPORT jboolean JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_cameraHoldsOrientation(JNIEnv*, jclass) {
    return dmcresource::spider::camera::holds_screen_orientation() ? JNI_TRUE : JNI_FALSE;
}

// Whether a cutscene's camera drives the view: camera mode films through it
// (no free camera, the gyroscope waits) until a finger takes it.
extern "C" JNIEXPORT jboolean JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_cameraFollowsCuts(JNIEnv*, jclass, jlong handle) {
    const SessionLock jni_lock{session_mutex()};
    return dmcresource::spider::camera::follows_cuts(from_handle(handle)) ? JNI_TRUE : JNI_FALSE;
}

// The camera bar's dials: "setting index[,index ...]\ttitle\tvalue" per dial
// (the first index is the dial's setting, the rest go with it).
extern "C" JNIEXPORT jobjectArray JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_cameraDials(JNIEnv* env, jclass) {
    try {
        const auto dials = dmcresource::spider::camera::dials();
        jobjectArray out = env->NewObjectArray(static_cast<jsize>(dials.size()), env->FindClass("java/lang/String"), nullptr);
        if (out == nullptr) return nullptr;
        for (std::size_t i = 0; i < dials.size(); ++i) {
            std::string keys = std::to_string(static_cast<int>(dials[i].key));
            for (const auto key : dials[i].with) keys += "," + std::to_string(static_cast<int>(key));
            const std::string row = keys + "\t" + dials[i].title + "\t" + dials[i].value;
            jstring text = new_utf(env, row.c_str());
            env->SetObjectArrayElement(out, static_cast<jsize>(i), text);
            env->DeleteLocalRef(text);
        }
        return out;
    } catch (...) { return nullptr; }
}

// Walking (core camera, ARCore in the shell): the phone's steps move the
// drone's eye; false when it does not walk.
extern "C" JNIEXPORT jboolean JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_walkActive(JNIEnv*, jclass) {
    return dmcresource::spider::camera::walk_active() ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_walk(JNIEnv*, jclass, jfloat yaw, jfloat forward, jfloat right,
                                                   jfloat up) {
    return dmcresource::spider::camera::walk(yaw, forward, right, up) ? JNI_TRUE : JNI_FALSE;
}

// Gyroscope (core camera): active in camera mode with it on; a reading of
// the phone (heading, elevation, roll) gives the camera's turn {yaw, pitch}.
extern "C" JNIEXPORT jboolean JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_gyroActive(JNIEnv*, jclass) {
    return dmcresource::spider::camera::gyro_active() ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jfloatArray JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_gyroTurn(JNIEnv* env, jclass, jfloat heading, jfloat elevation,
                                                       jfloat roll) {
    const auto turn = dmcresource::spider::camera::gyro_turn(heading, elevation, roll);
    jfloatArray out = env->NewFloatArray(2);
    if (out != nullptr) env->SetFloatArrayRegion(out, 0, 2, turn.data());
    return out;
}

extern "C" JNIEXPORT void JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_gyroReset(JNIEnv*, jclass) {
    dmcresource::spider::camera::gyro_reset();
}

extern "C" JNIEXPORT void JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_cameraLevel(JNIEnv*, jclass) {
    dmcresource::spider::camera::level_camera();
}

// Focus where a finger tapped (view render pixels); the line to show.
extern "C" JNIEXPORT jstring JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_cameraFocusAt(
        JNIEnv* env, jclass, jlong handle, jint width, jint height, jfloat yaw, jfloat pitch, jfloat zoom,
        jint render_flags, jfloat pan_x, jfloat pan_y, jfloat room_yaw, jboolean follow, jfloat dolly, jfloat x,
        jfloat y) {
    namespace cam = dmcresource::spider::camera;
    const SessionLock jni_lock{session_mutex()};
    try {
        const float units = cam::focus_at(from_handle(handle), width, height, yaw, pitch, zoom,
                                          static_cast<std::uint32_t>(render_flags),
                                          view_controls(pan_x, pan_y, room_yaw, follow, dolly), x, y);
        return new_utf(env, cam::focus_message(units).c_str());
    } catch (...) { return new_utf(env, ""); }
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_cameraFocusLock(JNIEnv* env, jclass) {
    namespace cam = dmcresource::spider::camera;
    const bool locked = cam::toggle_focus_lock();
    const std::string text = locked ? "AF lock: " + cam::focus_message(cam::focus_point()) : "Auto focus";
    return new_utf(env, text.c_str());
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_cameraPolarizerTurnable(JNIEnv*, jclass) {
    return dmcresource::spider::camera::polarizer_turnable() ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jfloat JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_cameraPolarizer(JNIEnv*, jclass, jfloat turn) {
    return dmcresource::spider::camera::turn_polarizer(turn);
}

extern "C" JNIEXPORT void JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_setCameraPolarizer(JNIEnv*, jclass, jfloat radians) {
    dmcresource::spider::camera::set_polarizer_angle(radians);
}

extern "C" JNIEXPORT void JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_beginVideo(JNIEnv*, jclass) {
    dmcresource::spider::camera::begin_video();
}

// What the viewfinder draws over the view: {float[] {shown, x, y, w, h,
// then x0, y0, x1, y1 per grid line}, the settings line}.
extern "C" JNIEXPORT jobjectArray JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_viewfinder(JNIEnv* env, jclass, jlong handle, jint width,
                                                         jint height, jfloat zoom, jboolean recording,
                                                         jint seconds) {
    try {
        dmcresource::spider::camera::Finder finder;
        {
            const SessionLock jni_lock{session_mutex()};
            finder = dmcresource::spider::camera::viewfinder(from_handle(handle), width, height, zoom,
                                                              recording == JNI_TRUE, seconds);
        }
        std::vector<jfloat> numbers{finder.shown ? 1.0F : 0.0F, finder.frame.x, finder.frame.y,
                                    finder.frame.width, finder.frame.height};
        for (const auto& line : finder.lines) numbers.insert(numbers.end(), line.begin(), line.end());
        jobjectArray out = env->NewObjectArray(2, env->FindClass("java/lang/Object"), nullptr);
        if (out == nullptr) return nullptr;
        jfloatArray floats = env->NewFloatArray(static_cast<jsize>(numbers.size()));
        if (floats == nullptr) return nullptr;
        env->SetFloatArrayRegion(floats, 0, static_cast<jsize>(numbers.size()), numbers.data());
        env->SetObjectArrayElement(out, 0, floats);
        jstring status = new_utf(env, finder.status.c_str());
        env->SetObjectArrayElement(out, 1, status);
        return out;
    } catch (...) { return nullptr; }
}

// What is under image pixel (x, y): "model|<joint>", "room|<joint>",
// "placed|<joint>" (place = true and an upward room surface was hit: the model now
// stands there) or "none|<joint>"; <joint> is empty when no joint is near.
extern "C" JNIEXPORT jstring JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_pickView(
        JNIEnv* env, jclass, jlong handle, jint requested_width,
        jint requested_height, jfloat yaw, jfloat pitch, jfloat zoom,
        jint render_flags, jfloat pan_x, jfloat pan_y, jfloat room_yaw,
        jboolean follow, jfloat dolly, jfloat x, jfloat y, jboolean place) {
    const SessionLock jni_lock{session_mutex()};
    const Session* session = from_handle(handle);
    if (session == nullptr) return nullptr;
    try {
        const auto controls = view_controls(pan_x, pan_y, room_yaw, follow, dolly);
        const auto pick = dmcresource::pick_session(
            session, requested_width, requested_height, yaw, pitch, zoom,
            static_cast<std::uint32_t>(render_flags), controls, x, y);
        std::string kind = pick.model ? "model" : pick.room ? "room" : "none";
        if (pick.room && pick.room_floor && !pick.model && place == JNI_TRUE) {
            dmcresource::stage_room::place_at(pick.room_point);
            kind = "placed";
        }
        const auto text = kind + "|" + pick.joint_name;
        return new_utf(env, text.c_str());
    } catch (...) { return nullptr; }
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_inspectionTopic(
        JNIEnv* env, jclass, jlong handle, jint topic) {
    const SessionLock jni_lock{session_mutex()};
    try {
        const auto document = dmcresource::inspect_session(from_handle(handle),
            static_cast<dmcresource::InspectionTopic>(topic));
        return new_utf(env, dmcresource::format_inspection_tree(document).c_str());
    } catch (...) { return new_utf(env, "Information unavailable"); }
}

// --- Read-only PAC assembly and MOT playback (v34) -------------------------
// Java supplies handles/file descriptors only; binding, evaluation, skinning
// and archive classification live in DMCNativeReader::Core. All calls happen
// on the UI thread that also renders, so a Session is never posed and drawn
// concurrently.

extern "C" JNIEXPORT jint JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_motionScriptSlot(
        JNIEnv*, jclass, jlong handle, jint script_index) {
    const SessionLock jni_lock{session_mutex()};
    if (script_index < 0) return -1;
    const auto slot = dmcresource::motion::motion_script_slot(
        from_handle(handle), static_cast<std::size_t>(script_index));
    return slot == std::numeric_limits<std::uint32_t>::max() ||
                   slot > static_cast<std::uint32_t>(
                              std::numeric_limits<jint>::max())
        ? -1
        : static_cast<jint>(slot);
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_motionScriptCanPlayMotion(
        JNIEnv*, jclass, jlong handle, jint script_index, jint motion_index) {
    const SessionLock jni_lock{session_mutex()};
    if (script_index < 0 || motion_index < 0) return JNI_FALSE;
    return dmcresource::motion::motion_script_can_play_motion(
               from_handle(handle),
               static_cast<std::size_t>(script_index),
               static_cast<std::size_t>(motion_index))
        ? JNI_TRUE
        : JNI_FALSE;
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_loadLibraryMotionScript(
        JNIEnv* env, jclass, jlong handle, jint script_index, jint motion_index) {
    const SessionLock jni_lock{session_mutex()};
    if (script_index < 0 || motion_index < 0) {
        return new_utf(env, "MotionScript: invalid index");
    }
    try {
        auto report = dmcresource::spider::phone::load_scripted(
            from_handle(handle),
            static_cast<std::size_t>(script_index),
            static_cast<std::size_t>(motion_index));
        return new_utf(env, report.detail.c_str());
    } catch (...) {
        return new_utf(env, "MotionScript: load failed");
    }
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_loadLibraryMotion(
        JNIEnv* env, jclass, jlong handle, jint index) {
    const SessionLock jni_lock{session_mutex()};
    Session* session = from_handle(handle);
    if (session == nullptr || index < 0 ||
        static_cast<std::size_t>(index) >= session->motion_library.size()) {
        return new_utf(env, "Motion: invalid library index");
    }
    try {
        const auto report = dmcresource::spider::phone::load_motion(
            session, static_cast<std::size_t>(index));
        return new_utf(env, report.detail.c_str());
    } catch (...) { return new_utf(env, "Motion: load failed"); }
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_loadMotion(
        JNIEnv* env, jclass, jlong handle, jint fd, jstring filename) {
    const SessionLock jni_lock{session_mutex()};
    Session* session = from_handle(handle);
    if (session == nullptr || fd < 0) return new_utf(env, "Motion: no model session");
    try {
        ReadOnlyMap mapped(fd);
        if (!mapped.valid()) return new_utf(env, "Motion: could not map selected file");
        const auto name = to_utf8(env, filename);
        const auto report = dmcresource::motion::load_motion(
            session, name, mapped.data(), mapped.size());
        session->chosen_motion = {};
        return new_utf(env, report.detail.c_str());
    } catch (...) { return new_utf(env, "Motion: load failed"); }
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_hasMotion(
        JNIEnv*, jclass, jlong handle) {
    const SessionLock jni_lock{session_mutex()};
    return dmcresource::motion::has_motion(from_handle(handle)) ? JNI_TRUE : JNI_FALSE;
}

// The stage's effect bank (st*_effect.pac): the layout's effects play from it.
extern "C" JNIEXPORT jstring JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_loadRoomEffects(
        JNIEnv* env, jclass, jint fd, jstring filename, jint slot) {
    if (fd < 0) return nullptr;
    ReadOnlyMap mapped(fd);
    if (!mapped.valid()) return nullptr;
    try {
        const auto name = to_utf8(env, filename);
        auto host = dmcresource::stage_room::make_effect_host(name, mapped.data(), mapped.size());
        if (!host) return nullptr;
        std::string detail = std::to_string(host->effect_banks.front().bank.records.size()) + " effect records, " +
                             std::to_string(host->effect_banks.front().textures.size()) + " textures";
        dmcresource::stage_room::set_effect_host(slot == 1 ? dmcresource::StageSlot::scene
                                                           : dmcresource::StageSlot::base,
                                                 std::move(host));
        return new_utf(env, detail.c_str());
    } catch (...) { return nullptr; }
}

extern "C" JNIEXPORT void JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_clearRoomEffects(JNIEnv*, jclass, jint slot) {
    dmcresource::stage_room::set_effect_host(
        slot == 1 ? dmcresource::StageSlot::scene : dmcresource::StageSlot::base, nullptr);
}

// Which stage companions a session uses (stage_slot.h): 1 its own (a stage
// scene), 0 the base room's.
extern "C" JNIEXPORT jint JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_stageSlot(JNIEnv*, jclass, jlong handle) {
    const SessionLock jni_lock{session_mutex()};
    return dmcresource::slot_for(from_handle(handle)) == dmcresource::StageSlot::scene ? 1 : 0;
}

// The stage a session is ("st001"), for keeping its own companions; empty
// when it is not a stage or carries no number.
extern "C" JNIEXPORT jstring JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_stageStem(JNIEnv* env, jclass, jlong handle) {
    const SessionLock jni_lock{session_mutex()};
    try {
        const auto* session = from_handle(handle);
        if (session == nullptr || session->stage == nullptr) return new_utf(env, "");
        int number = dmcresource::stage_markers::stage_number(session->stage->name);
        if (number < 0) number = dmcresource::stage_markers::stage_number(session->source_name);
        if (number < 0 || number > 999) return new_utf(env, "");
        char stem[8];
        std::snprintf(stem, sizeof stem, "st%03d", number);
        return new_utf(env, stem);
    } catch (...) { return new_utf(env, ""); }
}

// Clears one slot's stage configuration (a stage scene opens clean).
extern "C" JNIEXPORT void JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_clearStageConfig(JNIEnv*, jclass, jint slot) {
    dmcresource::stage_markers::set_current(
        slot == 1 ? dmcresource::StageSlot::scene : dmcresource::StageSlot::base, nullptr);
}

// The archives that come with the stage of `name` (stage_markers::
// stage_archives): {effect bank, configuration, sound bank}, or an empty array.
extern "C" JNIEXPORT jobjectArray JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_stageArchives(JNIEnv* env, jclass, jstring name) {
    try {
        const char* chars = name == nullptr ? nullptr : env->GetStringUTFChars(name, nullptr);
        const std::string text = chars == nullptr ? std::string{} : std::string{chars};
        if (chars != nullptr) env->ReleaseStringUTFChars(name, chars);
        const auto archives = dmcresource::stage_markers::stage_archives(text);
        jobjectArray out = env->NewObjectArray(archives ? 3 : 0, env->FindClass("java/lang/String"), nullptr);
        if (archives) {
            jstring effects = new_utf(env, archives->effects.c_str());
            jstring config = new_utf(env, archives->config.c_str());
            env->SetObjectArrayElement(out, 0, effects);
            env->SetObjectArrayElement(out, 1, config);
            env->DeleteLocalRef(effects);
            env->DeleteLocalRef(config);
            jstring sounds = new_utf(env, archives->sounds.c_str());
            env->SetObjectArrayElement(out, 2, sounds);
            env->DeleteLocalRef(sounds);
        }
        return out;
    } catch (...) { return nullptr; }
}

// The spawn points (POS) of the base room's configuration, by title, in
// their order (stage_markers::spawn_points).
extern "C" JNIEXPORT jobjectArray JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_baseSpawnPoints(JNIEnv* env, jclass) {
    try {
        const auto points = dmcresource::stage_markers::spawn_points(dmcresource::StageSlot::base);
        jobjectArray out = env->NewObjectArray(static_cast<jsize>(points.size()),
                                               env->FindClass("java/lang/String"), nullptr);
        for (std::size_t i = 0; i < points.size(); ++i) {
            jstring title = new_utf(env, points[i].title.c_str());
            env->SetObjectArrayElement(out, static_cast<jsize>(i), title);
            env->DeleteLocalRef(title);
        }
        return out;
    } catch (...) { return nullptr; }
}

// Puts the model on the base room's spawn point `index` (-1: back on the
// room's own floor spot); false when there is no such point or no room.
extern "C" JNIEXPORT jboolean JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_placeAtSpawn(JNIEnv*, jclass, jint index) {
    return dmcresource::spider::actions::choose_base_spawn(index) ? JNI_TRUE : JNI_FALSE;
}

// True when the room drawn with the session moves on its own (core
// room_animated: texture scrolls, effects): the viewer then redraws on a timer.
extern "C" JNIEXPORT jboolean JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_roomAnimated(JNIEnv*, jclass, jlong handle) {
    const SessionLock jni_lock{session_mutex()};
    return dmcresource::room_animated(from_handle(handle)) ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT void JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_setRoomBroken(JNIEnv*, jclass, jboolean broken) {
    dmcresource::stage_room::set_broken(broken == JNI_TRUE);
}

// Kinds (distinct flag values) of the HITS shown with the session: its own
// file, its stage scene, or the room around it. One string per kind:
// "flags|records|floors|walls|ceilings|rgb".
extern "C" JNIEXPORT jobjectArray JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_collisionKinds(JNIEnv* env, jclass, jlong handle) {
    const SessionLock jni_lock{session_mutex()};
    const Session* session = from_handle(handle);
    try {
        const auto kinds = dmcresource::spider::actions::shown_hits_kinds(session);
        jclass string_class = env->FindClass("java/lang/String");
        jobjectArray out = env->NewObjectArray(static_cast<jsize>(kinds.size()), string_class, nullptr);
        for (std::size_t i = 0; i < kinds.size(); ++i) {
            const auto color = dmcresource::collision_class_color(dmcresource::collision_color_class(kinds[i].flags));
            char text[128];
            std::snprintf(text, sizeof text, "%u|%zu|%zu|%zu|%zu|%u", kinds[i].flags, kinds[i].count,
                          kinds[i].floors, kinds[i].walls, kinds[i].ceilings,
                          (static_cast<unsigned>(color[0]) << 16U) | (static_cast<unsigned>(color[1]) << 8U) |
                              static_cast<unsigned>(color[2]));
            env->SetObjectArrayElement(out, static_cast<jsize>(i), new_utf(env, text));
        }
        return out;
    } catch (...) { return nullptr; }
}

// The core's account of the session's collision (spider collision_report.h):
// {title, summary, then one entry a group: "rgb|heading|line\nline..."},
// rgb -1 for a group without a colour. `attack`: the hitboxes, else HITS.
extern "C" JNIEXPORT jobjectArray JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_collisionReport(JNIEnv* env, jclass, jlong handle, jboolean attack) {
    const SessionLock jni_lock{session_mutex()};
    try {
        const auto* session = from_handle(handle);
        const auto report = attack == JNI_TRUE ? dmcresource::spider::actions::attack_collision_report(session)
                                               : dmcresource::spider::actions::stage_collision_report(session);
        std::vector<std::string> entries{report.title, report.summary};
        for (const auto& group : report.groups) {
            const long rgb = group.coloured ? (static_cast<long>(group.colour[0]) << 16) |
                                                  (static_cast<long>(group.colour[1]) << 8) | group.colour[2]
                                            : -1L;
            std::string entry = std::to_string(rgb) + "|" + group.heading + "|";
            for (std::size_t i = 0; i < group.lines.size(); ++i) {
                if (i > 0U) entry.push_back('\n');
                entry += group.lines[i];
            }
            entries.push_back(std::move(entry));
        }
        jclass string_class = env->FindClass("java/lang/String");
        jobjectArray out = env->NewObjectArray(static_cast<jsize>(entries.size()), string_class, nullptr);
        for (std::size_t i = 0; i < entries.size(); ++i) {
            env->SetObjectArrayElement(out, static_cast<jsize>(i), new_utf(env, entries[i].c_str()));
        }
        return out;
    } catch (...) { return nullptr; }
}

// The start screen's Info, written by the core from the module registry.
extern "C" JNIEXPORT jstring JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_welcomeText(JNIEnv* env, jclass, jstring app_version) {
    try {
        return new_utf(env, 
            dmcresource::spider::actions::welcome_text(to_utf8(env, app_version), DMC_NATIVE_READER_BUILD_SHA)
                .c_str());
    } catch (...) { return nullptr; }
}

// ---- Crash notes (crash_recorder.h): a fatal signal leaves a note in
// `path`; the shell shows it at the next start.

extern "C" JNIEXPORT void JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_installCrashRecorder(JNIEnv* env, jclass, jstring path) {
    try {
        dmcresource::crash_recorder::install(to_utf8(env, path));
    } catch (...) {}
}

extern "C" JNIEXPORT void JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_setCrashContext(JNIEnv* env, jclass, jstring text) {
    try {
        dmcresource::crash_recorder::set_context(to_utf8(env, text));
    } catch (...) {}
}

// Stops the process the way a native fault would, for the emulator check of
// the crash notes. The shell calls it only in a debuggable build, on an
// explicit test extra.
extern "C" JNIEXPORT void JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_testCrash(JNIEnv*, jclass) {
    std::abort();
}

// The open session's Info, written by spider::actions::session_info_text:
// the shell passes its title, the navigation depth and Back's title, and
// the staged files as role, name pairs in one array.
extern "C" JNIEXPORT jstring JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_sessionInfoText(
        JNIEnv* env, jclass, jlong handle, jstring title, jint navigation_depth,
        jstring back_title, jobjectArray staged) {
    const SessionLock jni_lock{session_mutex()};
    try {
        const std::string title_text = to_utf8(env, title);
        const std::string back_text = to_utf8(env, back_title);
        dmcresource::spider::actions::InfoContext context;
        context.title = title_text;
        context.navigation_depth = navigation_depth > 0 ? static_cast<std::size_t>(navigation_depth) : 0U;
        context.back_title = back_text;
        const jsize count = staged == nullptr ? 0 : env->GetArrayLength(staged);
        for (jsize index = 0; index + 1 < count; index += 2) {
            auto* role = static_cast<jstring>(env->GetObjectArrayElement(staged, index));
            auto* name = static_cast<jstring>(env->GetObjectArrayElement(staged, index + 1));
            context.staged.push_back({to_utf8(env, role), to_utf8(env, name)});
            if (role != nullptr) env->DeleteLocalRef(role);
            if (name != nullptr) env->DeleteLocalRef(name);
        }
        const auto text = dmcresource::spider::actions::session_info_text(from_handle(handle), context);
        return new_utf(env, text.c_str());
    } catch (...) { return new_utf(env, "Information unavailable"); }
}

// ---- Spider stage / sound / export actions (spider/stage_actions.h) ----
//
// JNI only maps handles, file descriptors and bitmaps and hands the typed
// results to passive Java records; every decision and every line of text
// comes from the C++ action.

namespace {

namespace stage_actions = dmcresource::spider::actions;

jstring utf(JNIEnv* env, const std::string& text) { return new_utf(env, text.c_str()); }

jobjectArray utf_array(JNIEnv* env, const std::vector<std::string>& values) {
    jclass string_class = env->FindClass("java/lang/String");
    jobjectArray out = env->NewObjectArray(static_cast<jsize>(values.size()), string_class, nullptr);
    for (std::size_t i = 0; out != nullptr && i < values.size(); ++i) {
        jstring value = utf(env, values[i]);
        env->SetObjectArrayElement(out, static_cast<jsize>(i), value);
        env->DeleteLocalRef(value);
    }
    return out;
}

jintArray int_array(JNIEnv* env, const std::vector<int>& values) {
    jintArray out = env->NewIntArray(static_cast<jsize>(values.size()));
    if (out != nullptr && !values.empty()) {
        env->SetIntArrayRegion(out, 0, static_cast<jsize>(values.size()), reinterpret_cast<const jint*>(values.data()));
    }
    return out;
}

// ActionOutcome(boolean ok, int step, String message, int marker, String title, long session)
jobject outcome_object(JNIEnv* env, const stage_actions::ActionOutcome& o, jlong opened = 0) {
    jclass type = env->FindClass("com/dmcrengine/nativeviewer/ActionOutcome");
    if (type == nullptr) return nullptr;
    jmethodID make = env->GetMethodID(type, "<init>", "(ZILjava/lang/String;ILjava/lang/String;J)V");
    if (make == nullptr) return nullptr;
    return env->NewObject(type, make, o.ok ? JNI_TRUE : JNI_FALSE, static_cast<jint>(o.step), utf(env, o.message),
                          static_cast<jint>(o.marker), utf(env, o.title), opened);
}

// NativeMenu(String title, String message, int[] ids, String[] labels, String[] icons)
jobject menu_object(JNIEnv* env, const stage_actions::Menu& menu) {
    jclass type = env->FindClass("com/dmcrengine/nativeviewer/NativeMenu");
    if (type == nullptr) return nullptr;
    jmethodID make = env->GetMethodID(
        type, "<init>", "(Ljava/lang/String;Ljava/lang/String;[I[Ljava/lang/String;[Ljava/lang/String;)V");
    if (make == nullptr) return nullptr;
    std::vector<int> ids;
    std::vector<std::string> labels, icons;
    for (const auto& item : menu.items) {
        ids.push_back(item.id);
        labels.push_back(item.label);
        icons.push_back(item.icon);
    }
    return env->NewObject(type, make, utf(env, menu.title), utf(env, menu.message), int_array(env, ids),
                          utf_array(env, labels), utf_array(env, icons));
}

}  // namespace

// The animation strip (spider motion_strip): MotionCard[] with
// MotionCard(String name, int libraryIndex, int stagedIndex, int packSlot,
// boolean separatorBefore, String separatorDescription, String kind,
// String stem, String description, int[] scriptIndexes,
// String[] scriptLabels, String[] scriptDescriptions).
extern "C" JNIEXPORT jobjectArray JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_motionStrip(JNIEnv* env, jclass, jlong handle,
                                                          jboolean with_library, jobjectArray staged) {
    const SessionLock jni_lock{session_mutex()};
    try {
        std::vector<std::string> staged_names;
        const jsize count = staged == nullptr ? 0 : env->GetArrayLength(staged);
        for (jsize index = 0; index < count; ++index) {
            auto* name = static_cast<jstring>(env->GetObjectArrayElement(staged, index));
            staged_names.push_back(to_utf8(env, name));
            if (name != nullptr) env->DeleteLocalRef(name);
        }
        const auto cards = dmcresource::spider::actions::motion_strip(from_handle(handle),
                                                                      with_library == JNI_TRUE, staged_names);
        jclass type = env->FindClass("com/dmcrengine/nativeviewer/MotionCard");
        if (type == nullptr) return nullptr;
        jmethodID make = env->GetMethodID(type, "<init>",
            "(Ljava/lang/String;IIIZLjava/lang/String;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;"
            "[I[Ljava/lang/String;[Ljava/lang/String;)V");
        if (make == nullptr) return nullptr;
        jobjectArray out = env->NewObjectArray(static_cast<jsize>(cards.size()), type, nullptr);
        if (out == nullptr) return nullptr;
        for (std::size_t index = 0; index < cards.size(); ++index) {
            const auto& card = cards[index];
            std::vector<int> scripts;
            std::vector<std::string> labels, descriptions;
            for (const auto& button : card.scripts) {
                scripts.push_back(button.script_index);
                labels.push_back(button.label);
                descriptions.push_back(button.description);
            }
            // One frame per card: its strings and arrays go when the card is stored.
            if (env->PushLocalFrame(16) != 0) return nullptr;
            jobject item = env->NewObject(type, make, utf(env, card.name), static_cast<jint>(card.library_index),
                                          static_cast<jint>(card.staged_index), static_cast<jint>(card.pack_slot),
                                          card.separator_before ? JNI_TRUE : JNI_FALSE,
                                          utf(env, card.separator_description), utf(env, card.kind),
                                          utf(env, card.stem), utf(env, card.description), int_array(env, scripts),
                                          utf_array(env, labels), utf_array(env, descriptions));
            item = env->PopLocalFrame(item);
            if (item == nullptr) return nullptr;
            env->SetObjectArrayElement(out, static_cast<jsize>(index), item);
            env->DeleteLocalRef(item);
        }
        return out;
    } catch (...) { return nullptr; }
}

// The stage a base room preset holds, for its square ("st001"; "" none).
extern "C" JNIEXPORT jstring JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_presetLabel(JNIEnv* env, jclass, jstring room) {
    try {
        return utf(env, dmcresource::spider::actions::preset_label(to_utf8(env, room)));
    } catch (...) { return nullptr; }
}

extern "C" JNIEXPORT jobject JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_loadStageConfig(JNIEnv* env, jclass, jint fd, jstring filename,
                                                              jint slot) {
    stage_actions::ActionOutcome outcome;
    // Into the base room's set or the opened stage's (stage_slot.h).
    dmcresource::set_active_slot(slot == 1 ? dmcresource::StageSlot::scene : dmcresource::StageSlot::base);
    try {
        const auto name = to_utf8(env, filename);
        if (fd >= 0) {
            ReadOnlyMap mapped(fd);
            const SessionLock jni_lock{session_mutex()};
            outcome = stage_actions::load_stage_config(name, mapped.valid() ? mapped.data() : nullptr,
                                                       mapped.valid() ? mapped.size() : 0U);
        } else {
            outcome = stage_actions::load_stage_config(name, nullptr, 0U);
        }
    } catch (...) {
    }
    return outcome_object(env, outcome);
}

extern "C" JNIEXPORT jobject JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_holdView(
        JNIEnv* env, jclass, jlong handle, jint requested_width,
        jint requested_height, jfloat yaw, jfloat pitch, jfloat zoom,
        jint render_flags, jfloat pan_x, jfloat pan_y, jfloat room_yaw,
        jboolean follow, jfloat dolly, jfloat x, jfloat y, jboolean joints, jboolean scrub) {
    const SessionLock jni_lock{session_mutex()};
    const auto controls = view_controls(pan_x, pan_y, room_yaw, follow, dolly);
    return outcome_object(env, stage_actions::hold_view(from_handle(handle), requested_width, requested_height, yaw,
                                                        pitch, zoom, static_cast<std::uint32_t>(render_flags),
                                                        controls, x, y, joints == JNI_TRUE, scrub == JNI_TRUE));
}

// MarkerCard(String title, String[] names, String[] values, NativeMenu actions)
extern "C" JNIEXPORT jobject JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_markerCard(JNIEnv* env, jclass, jint marker) {
    const SessionLock jni_lock{session_mutex()};
    try {
        const auto card = stage_actions::marker_card(marker);
        if (card.title.empty()) return nullptr;
        std::vector<std::string> names, values;
        for (const auto& [name, value] : card.rows) {
            names.push_back(name);
            values.push_back(value);
        }
        stage_actions::Menu buttons{.title = card.title, .message = {}, .items = card.actions};
        jclass type = env->FindClass("com/dmcrengine/nativeviewer/MarkerCard");
        if (type == nullptr) return nullptr;
        jmethodID make = env->GetMethodID(
            type, "<init>",
            "(Ljava/lang/String;[Ljava/lang/String;[Ljava/lang/String;Lcom/dmcrengine/nativeviewer/NativeMenu;)V");
        if (make == nullptr) return nullptr;
        return env->NewObject(type, make, utf(env, card.title), utf_array(env, names), utf_array(env, values),
                              menu_object(env, buttons));
    } catch (...) { return nullptr; }
}

extern "C" JNIEXPORT jobject JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_runMarkerCardAction(JNIEnv* env, jclass, jint marker, jint id) {
    const SessionLock jni_lock{session_mutex()};
    std::unique_ptr<Session> opened;
    const auto outcome = stage_actions::run_marker_card_action(marker, id, &opened);
    return outcome_object(env, outcome, opened ? to_handle(opened.release()) : 0);
}

extern "C" JNIEXPORT jobject JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_soundMenu(JNIEnv* env, jclass, jlong handle) {
    const SessionLock jni_lock{session_mutex()};
    try {
        return menu_object(env, stage_actions::sound_menu(from_handle(handle)));
    } catch (...) { return nullptr; }
}

// Every effect the view can play, and playing one (-1 stops); the core
// writes the rows and the line.
extern "C" JNIEXPORT jobject JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_effectMenu(JNIEnv* env, jclass, jlong handle) {
    const SessionLock jni_lock{session_mutex()};
    try {
        return menu_object(env, stage_actions::effect_menu(from_handle(handle)));
    } catch (...) { return nullptr; }
}

// Every action of the archive's scripts, and playing one: the report, as
// loadLibraryMotionScript gives it.
extern "C" JNIEXPORT jobject JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_actionMenu(JNIEnv* env, jclass, jlong handle) {
    const SessionLock jni_lock{session_mutex()};
    try {
        return menu_object(env, stage_actions::action_menu(from_handle(handle)));
    } catch (...) { return nullptr; }
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_loadAction(JNIEnv* env, jclass, jlong handle, jint id) {
    const SessionLock jni_lock{session_mutex()};
    return new_utf(env, stage_actions::play_action(from_handle(handle), id).c_str());
}

extern "C" JNIEXPORT jobject JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_playEffect(JNIEnv* env, jclass, jlong handle, jint id) {
    const SessionLock jni_lock{session_mutex()};
    return outcome_object(env, stage_actions::play_effect(from_handle(handle), id));
}

namespace {

// SoundPcm(int sampleRate, short[] samples, String message)
jobject pcm_object(JNIEnv* env, const stage_actions::SoundPcm& pcm) {
    jshortArray samples = env->NewShortArray(static_cast<jsize>(pcm.samples.size()));
    if (samples == nullptr) return nullptr;
    if (!pcm.samples.empty()) {
        env->SetShortArrayRegion(samples, 0, static_cast<jsize>(pcm.samples.size()),
                                 reinterpret_cast<const jshort*>(pcm.samples.data()));
    }
    jclass type = env->FindClass("com/dmcrengine/nativeviewer/SoundPcm");
    if (type == nullptr) return nullptr;
    jmethodID make = env->GetMethodID(type, "<init>", "(I[SLjava/lang/String;)V");
    if (make == nullptr) return nullptr;
    return env->NewObject(type, make, static_cast<jint>(pcm.sample_rate), samples, utf(env, pcm.message));
}

dmcresource::StageSlot stage_slot(jint slot) {
    return slot == 1 ? dmcresource::StageSlot::scene : dmcresource::StageSlot::base;
}

}  // namespace

extern "C" JNIEXPORT jobject JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_soundPcm(JNIEnv* env, jclass, jlong handle, jint index) {
    const SessionLock jni_lock{session_mutex()};
    try {
        return pcm_object(env, stage_actions::sound_pcm(from_handle(handle), index));
    } catch (...) { return nullptr; }
}

// The stage's sound bank (snd_rNNN.pac) of a slot: loaded, cleared, listed, played.
extern "C" JNIEXPORT jstring JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_loadRoomSounds(JNIEnv* env, jclass, jint fd, jstring filename, jint slot) {
    if (fd < 0) return nullptr;
    ReadOnlyMap mapped(fd);
    if (!mapped.valid()) return nullptr;
    try {
        auto host = dmcresource::stage_room::make_sound_host(to_utf8(env, filename), mapped.data(), mapped.size());
        if (host == nullptr) return nullptr;
        const std::string detail = std::to_string(host->count) + " sounds";
        dmcresource::stage_room::set_sound_host(stage_slot(slot), std::move(host));
        return new_utf(env, detail.c_str());
    } catch (...) { return nullptr; }
}

extern "C" JNIEXPORT void JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_clearRoomSounds(JNIEnv*, jclass, jint slot) {
    dmcresource::stage_room::set_sound_host(stage_slot(slot), nullptr);
}

extern "C" JNIEXPORT jobject JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_roomSoundMenu(JNIEnv* env, jclass, jint slot) {
    const SessionLock jni_lock{session_mutex()};
    try {
        const auto host = dmcresource::stage_room::sound_host(stage_slot(slot));
        return menu_object(env, stage_actions::sound_menu(host != nullptr ? host->bank.get() : nullptr));
    } catch (...) { return nullptr; }
}

extern "C" JNIEXPORT jobject JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_roomSoundPcm(JNIEnv* env, jclass, jint slot, jint index) {
    const SessionLock jni_lock{session_mutex()};
    try {
        const auto host = dmcresource::stage_room::sound_host(stage_slot(slot));
        return pcm_object(env, stage_actions::sound_pcm(host != nullptr ? host->bank.get() : nullptr, index));
    } catch (...) { return nullptr; }
}

// The game's common effect bank (static_effect.pac), for every view.
extern "C" JNIEXPORT jstring JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_loadCommonEffects(JNIEnv* env, jclass, jint fd, jstring filename) {
    if (fd < 0) return nullptr;
    ReadOnlyMap mapped(fd);
    if (!mapped.valid()) return nullptr;
    try {
        auto host = dmcresource::stage_room::make_effect_host(to_utf8(env, filename), mapped.data(), mapped.size());
        if (!host || host->effect_banks.empty()) return nullptr;
        const std::string detail = std::to_string(host->effect_banks.front().bank.records.size()) + " effect records, " +
                                   std::to_string(host->effect_banks.front().textures.size()) + " textures";
        dmcresource::stage_room::set_common_effect_host(std::move(host));
        return new_utf(env, detail.c_str());
    } catch (...) { return nullptr; }
}

// Another enemy's archive whose effects the opened one starts too.
extern "C" JNIEXPORT jstring JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_loadLenderEffects(JNIEnv* env, jclass, jint fd, jstring filename) {
    if (fd < 0) return nullptr;
    ReadOnlyMap mapped(fd);
    if (!mapped.valid()) return nullptr;
    try {
        auto host = dmcresource::stage_room::make_lender_host(to_utf8(env, filename), mapped.data(), mapped.size());
        if (!host) return nullptr;
        std::size_t records = 0U;
        for (const auto& bank : host->effect_banks) records += bank.bank.records.size();
        dmcresource::stage_room::set_lender_host(std::move(host));
        return new_utf(env, (std::to_string(records) + " effect records").c_str());
    } catch (...) { return nullptr; }
}

extern "C" JNIEXPORT void JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_clearCommonEffects(JNIEnv*, jclass) {
    dmcresource::stage_room::set_common_effect_host(nullptr);
}

// The bar of view tools (spider/tool_bar.h): six strings a button.
extern "C" JNIEXPORT jobjectArray JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_toolBar(
        JNIEnv* env, jclass, jlong handle, jboolean uv_view, jboolean wireframe, jboolean bones, jboolean shadows, jboolean bounds, jboolean normals,
        jboolean stage_collision, jboolean sound_playing, jboolean flying, jint hitboxes) {
    const SessionLock jni_lock{session_mutex()};
    try {
        std::vector<std::string> out;
        for (const auto& b : dmcresource::spider::tool_bar(
                 from_handle(handle), {.uv_view = uv_view == JNI_TRUE, .wireframe = wireframe == JNI_TRUE, .bones = bones == JNI_TRUE,
                                       .shadows = shadows == JNI_TRUE, .bounds = bounds == JNI_TRUE, .normals = normals == JNI_TRUE,
                                       .stage_collision = stage_collision == JNI_TRUE,
                                       .sound_playing = sound_playing == JNI_TRUE, .flying = flying == JNI_TRUE,
                                       .info_shown = false, .hitboxes = hitboxes}))
            out.insert(out.end(), {std::to_string(static_cast<int>(b.id)), b.glyph, b.name, b.help, b.detail, b.on ? "1" : "0"});
        return utf_array(env, out);
    } catch (...) { return nullptr; }
}

// ---- Fingers on the view (spider/touch.h) ----------------------------------
namespace {
namespace fingers = dmcresource::spider::touch;
struct TouchState final {
    fingers::Recogniser recogniser;
    std::vector<fingers::Event> events;
};
constexpr jsize kTouchView = 8, kTouchEvent = 7;

bool read_touch_view(JNIEnv* env, jfloatArray from, fingers::View* out) {
    if (from == nullptr || env->GetArrayLength(from) < kTouchView) return false;
    jfloat v[kTouchView]{};
    env->GetFloatArrayRegion(from, 0, kTouchView, v);
    *out = {{v[0], v[1], v[2], v[3], v[4], v[5]}, v[6], v[7] != 0.0F};
    return true;
}

// The view back into its array, the events as {act, x, y, x2, y2, value, value2}; null: none.
jfloatArray write_touch(JNIEnv* env, const TouchState& state, const fingers::View& view, jfloatArray to) {
    const jfloat v[kTouchView]{view.orbit.yaw, view.orbit.pitch, view.orbit.zoom, view.orbit.pan_x,
                               view.orbit.pan_y, view.orbit.room_yaw, view.dolly, view.follow ? 1.0F : 0.0F};
    env->SetFloatArrayRegion(to, 0, kTouchView, v);
    if (state.events.empty()) return nullptr;
    std::vector<jfloat> flat;
    for (const auto& e : state.events) flat.insert(flat.end(), {static_cast<jfloat>(e.act), e.x, e.y, e.x2, e.y2, e.value, e.value2});
    jfloatArray out = env->NewFloatArray(static_cast<jsize>(flat.size()));
    if (out != nullptr) env->SetFloatArrayRegion(out, 0, static_cast<jsize>(flat.size()), flat.data());
    return out;
}
// What a gesture may need of the session, asked for only then.
fingers::Host touch_host(jlong handle) {
    fingers::Host host;
    if (handle == 0) return host;
    host.take_camera = [handle]() -> std::optional<dmcresource::view_gesture::Orbit> {
        const SessionLock jni_lock{session_mutex()};
        const auto at = dmcresource::demo::take_camera(from_handle(handle));
        if (!at) return std::nullopt;
        dmcresource::camera::enter_fly(at->eye);
        return dmcresource::view_gesture::Orbit{at->yaw, at->pitch, at->zoom, 0.0F, 0.0F, 0.0F};
    };
    host.camera_metrics = [handle] {
        const SessionLock jni_lock{session_mutex()};
        return std::pair{dmcresource::session_camera_distance(from_handle(handle)), dmcresource::session_dolly_limit(from_handle(handle))};
    };
    return host;
}
TouchState* touch_state(jlong handle) { return reinterpret_cast<TouchState*>(handle); }
}  // namespace

extern "C" JNIEXPORT jlong JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_touchNew(JNIEnv*, jclass) {
    return reinterpret_cast<jlong>(new (std::nothrow) TouchState{});
}

// `on`: {id, x, y} of every finger.
extern "C" JNIEXPORT jfloatArray JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_touchSend(
        JNIEnv* env, jclass, jlong touch, jlong handle, jint phase, jint changed, jfloatArray on, jdouble seconds, jint width,
        jint height, jfloat density, jfloat per_mm, jint allowed, jboolean room, jboolean flat, jfloatArray view) {
    TouchState* state = touch_state(touch);
    fingers::View held;
    if (state == nullptr || on == nullptr || phase < 0 || phase > 3 || !read_touch_view(env, view, &held)) return nullptr;
    try {
        const jsize count = env->GetArrayLength(on);
        std::vector<jfloat> raw(static_cast<std::size_t>(count));
        env->GetFloatArrayRegion(on, 0, count, raw.data());
        std::vector<fingers::Finger> all;
        for (std::size_t i = 0; i + 2U < raw.size(); i += 3U) all.push_back({static_cast<std::int64_t>(raw[i]), raw[i + 1U], raw[i + 2U]});
        const fingers::Host host = touch_host(handle);
        const fingers::Surface surface{width, height, density, per_mm, static_cast<std::uint32_t>(allowed), room == JNI_TRUE, flat == JNI_TRUE};
        state->events = state->recogniser.touch(static_cast<fingers::Phase>(phase), changed, all, seconds, surface, host, &held);
        return write_touch(env, *state, held, view);
    } catch (...) { return nullptr; }
}

extern "C" JNIEXPORT jfloatArray JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_touchTick(JNIEnv* env, jclass, jlong touch, jdouble seconds, jboolean flat, jfloatArray view) {
    TouchState* state = touch_state(touch);
    fingers::View held;
    if (state == nullptr || !read_touch_view(env, view, &held)) return nullptr;
    try {
        fingers::Surface surface;
        surface.flat = flat == JNI_TRUE;
        state->events = state->recogniser.tick(seconds, surface, &held);
        return write_touch(env, *state, held, view);
    } catch (...) { return nullptr; }
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_touchLine(JNIEnv* env, jclass, jlong touch, jint index) {
    const TouchState* state = touch_state(touch);
    return state == nullptr || index < 0 || static_cast<std::size_t>(index) >= state->events.size()
               ? nullptr : utf(env, state->events[static_cast<std::size_t>(index)].line);
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_touchBusy(JNIEnv*, jclass, jlong touch) {
    return touch != 0 && touch_state(touch)->recogniser.busy() ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_touchMoving(JNIEnv*, jclass, jlong touch) {
    return touch != 0 && touch_state(touch)->recogniser.moving() ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT void JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_touchScrub(JNIEnv*, jclass, jlong touch) {
    if (touch != 0) touch_state(touch)->recogniser.scrub();
}

extern "C" JNIEXPORT void JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_touchClear(JNIEnv*, jclass, jlong touch) {
    if (touch != 0) touch_state(touch)->recogniser.clear();
}

// A flat picture's place and touches (picture_view.h); `state` holds the
// twelve numbers of picture_view::State between the calls.
namespace {
namespace flat = dmcresource::picture_view;
constexpr jsize kFlatState = 12;
bool read_flat(JNIEnv* env, jdoubleArray state, flat::State* out) {
    if (state == nullptr || env->GetArrayLength(state) < kFlatState) return false;
    jdouble v[kFlatState]{};
    env->GetDoubleArrayRegion(state, 0, kFlatState, v);
    const auto f = [&](int i) { return static_cast<float>(v[i]); };
    *out = {f(0), f(1), f(2), static_cast<int>(v[3]), f(4), f(5), f(6), f(7), v[8], v[9], f(10), f(11)};
    return true;
}
}  // namespace

extern "C" JNIEXPORT jfloatArray JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_picturePlace(JNIEnv* env, jclass, jdoubleArray state, jfloat width, jfloat height,
                                                           jfloat picture_width, jfloat picture_height) {
    flat::State held;
    if (!read_flat(env, state, &held)) return nullptr;
    const auto r = flat::place(held, {width, height}, {picture_width, picture_height});
    const jfloat values[4]{r.x, r.y, r.width, r.height};
    jfloatArray out = env->NewFloatArray(4);
    if (out != nullptr) env->SetFloatArrayRegion(out, 0, 4, values);
    return out;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_pictureTouch(JNIEnv* env, jclass, jdoubleArray state, jint phase, jint changed,
                                                           jfloatArray on, jdouble seconds, jfloat density, jfloat width, jfloat height,
                                                           jfloat picture_width, jfloat picture_height) {
    flat::State held;
    if (on == nullptr || phase < 0 || phase > 3 || !read_flat(env, state, &held)) return JNI_FALSE;
    try {
        std::vector<jfloat> raw(static_cast<std::size_t>(env->GetArrayLength(on)));
        env->GetFloatArrayRegion(on, 0, static_cast<jsize>(raw.size()), raw.data());
        std::vector<fingers::Finger> all;
        for (std::size_t i = 0; i + 2U < raw.size(); i += 3U) all.push_back({static_cast<std::int64_t>(raw[i]), raw[i + 1U], raw[i + 2U]});
        const bool shown = flat::touch(held, static_cast<fingers::Phase>(phase), changed, all, seconds, density, {width, height},
                                       {picture_width, picture_height});
        const jdouble v[kFlatState]{held.zoom, held.pan_x, held.pan_y, static_cast<jdouble>(held.fingers), held.mid_x, held.mid_y,
                                    held.span, held.strayed, held.down_at, held.tap_at, held.tap_x, held.tap_y};
        env->SetDoubleArrayRegion(state, 0, kFlatState, v);
        return shown ? JNI_TRUE : JNI_FALSE;
    } catch (...) { return JNI_FALSE; }
}

// The gestures the user may switch off; an item's id is its bit.
extern "C" JNIEXPORT jobject JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_gestureMenu(JNIEnv* env, jclass) {
    try {
        stage_actions::Menu menu{.title = "Gestures", .message = fingers::kGesturesAlways, .items = {}};
        for (auto& [bit, words] : fingers::gesture_list()) menu.items.push_back({static_cast<int>(bit), std::move(words), {}});
        return menu_object(env, menu);
    } catch (...) { return nullptr; }
}

// A phone as the camera (spider/phone_camera.h): the state, the window, its
// button, the code as ARGB (a square), the phone's fingers onto the view.
extern "C" JNIEXPORT jint JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_phoneState(JNIEnv*, jclass) {
    try { return static_cast<jint>(dmcresource::spider::phone::state_now().state); } catch (...) { return 0; }
}

extern "C" JNIEXPORT jobject JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_phoneMenu(JNIEnv* env, jclass) {
    try { return menu_object(env, dmcresource::spider::phone::menu_now()); } catch (...) { return nullptr; }
}

extern "C" JNIEXPORT void JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_phonePress(JNIEnv*, jclass, jint id) {
    try { dmcresource::spider::phone::press_now(id); } catch (...) {}
}

extern "C" JNIEXPORT jintArray JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_phoneCode(JNIEnv* env, jclass, jint scale) {
    try {
        int side = 0;
        const auto rgba = dmcresource::spider::phone::shared().code(scale, &side);
        if (rgba.empty()) return nullptr;
        std::vector<int> pixels(rgba.size() / 4U);
        for (std::size_t i = 0; i < pixels.size(); ++i) pixels[i] = rgba[i * 4U] == 0U ? static_cast<int>(0xFF000000U) : -1;
        return int_array(env, pixels);
    } catch (...) { return nullptr; }
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_phoneJoin(JNIEnv* env, jclass, jstring link, jboolean hand) {
    try { return dmcresource::spider::phone::guest().join(to_utf8(env, link), hand == JNI_TRUE) ? JNI_TRUE : JNI_FALSE; } catch (...) { return JNI_FALSE; }
}

// What is open for Blender (spider/blender.h): the .glb, null when there is
// no model; `said`: {its file name, the message}.
extern "C" JNIEXPORT jbyteArray JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_blenderModel(JNIEnv* env, jclass, jlong handle, jstring name, jfloat frame, jobjectArray said) {
    const SessionLock jni_lock{session_mutex()};
    try {
        const auto handoff = dmcresource::spider::blender::make(from_handle(handle), to_utf8(env, name), frame);
        if (said != nullptr && env->GetArrayLength(said) >= 2) {
            env->SetObjectArrayElement(said, 0, utf(env, handoff.files.empty() ? std::string{} : handoff.files.front().name));
            env->SetObjectArrayElement(said, 1, utf(env, handoff.message));
        }
        if (handoff.files.empty()) return nullptr;
        const auto& bytes = handoff.files.front().bytes;
        jbyteArray out = env->NewByteArray(static_cast<jsize>(bytes.size()));
        if (out != nullptr) env->SetByteArrayRegion(out, 0, static_cast<jsize>(bytes.size()), reinterpret_cast<const jbyte*>(bytes.data()));
        return out;
    } catch (...) { return nullptr; }
}

// A Java-held clock: {end, loop start, frame, playing, sound} (spider/playback.h).
namespace {
constexpr jsize kClock = 5;
bool read_clock(JNIEnv* env, jfloatArray from, dmcresource::spider::playback::Clock* out) {
    if (from == nullptr || env->GetArrayLength(from) < kClock) return false;
    jfloat v[kClock]{};
    env->GetFloatArrayRegion(from, 0, kClock, v);
    *out = {v[0], v[1], v[2], v[3] != 0.0F, v[4] != 0.0F};
    return true;
}
void write_clock(JNIEnv* env, const dmcresource::spider::playback::Clock& c, jfloatArray to) {
    const jfloat v[kClock]{c.end, c.loop_start, c.frame, c.playing ? 1.0F : 0.0F, c.sound ? 1.0F : 0.0F};
    env->SetFloatArrayRegion(to, 0, kClock, v);
}
}  // namespace

extern "C" JNIEXPORT void JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_playbackBind(JNIEnv* env, jclass, jlong handle, jfloatArray clock) {
    if (clock == nullptr || env->GetArrayLength(clock) < kClock) return;
    const SessionLock jni_lock{session_mutex()};
    try { write_clock(env, dmcresource::spider::playback::bind(from_handle(handle)), clock); } catch (...) { write_clock(env, {}, clock); }
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_playbackStart(JNIEnv* env, jclass, jfloatArray clock) {
    dmcresource::spider::playback::Clock c;
    if (!read_clock(env, clock, &c)) return JNI_FALSE;
    const bool ok = dmcresource::spider::playback::start(&c);
    write_clock(env, c, clock);
    return ok ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT void JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_playbackSeek(JNIEnv* env, jclass, jfloatArray clock, jfloat frame) {
    dmcresource::spider::playback::Clock c;
    if (!read_clock(env, clock, &c)) return;
    dmcresource::spider::playback::seek(&c, frame);
    write_clock(env, c, clock);
}

// Bits: 1 the sound starts again from the clock's frame, 2 it has ended.
extern "C" JNIEXPORT jint JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_playbackAdvance(JNIEnv* env, jclass, jfloatArray clock, jfloat seconds, jfloat speed) {
    dmcresource::spider::playback::Clock c;
    if (!read_clock(env, clock, &c)) return 0;
    const auto step = dmcresource::spider::playback::advance(&c, seconds, speed, true);
    write_clock(env, c, clock);
    return (step.sound_again ? 1 : 0) | (step.ended ? 2 : 0);
}

// This phone in the hand, looking through another device's camera: its picture
// (JPEG, when newer than number[0]), a photo to save, the sensors, the fingers
// ({id, x, y} each), the buttons over the picture.
namespace {
jbyteArray java_bytes(JNIEnv* env, const std::vector<std::uint8_t>& from) {
    if (from.empty() || from.size() > 0x7FFFFFFFU) return nullptr;
    jbyteArray out = env->NewByteArray(static_cast<jsize>(from.size()));
    if (out != nullptr) env->SetByteArrayRegion(out, 0, static_cast<jsize>(from.size()), reinterpret_cast<const jbyte*>(from.data()));
    return out;
}
}  // namespace
extern "C" JNIEXPORT jboolean JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_phoneLooksThrough(JNIEnv*, jclass) {
    try { return dmcresource::spider::phone::guest().looks_through() ? JNI_TRUE : JNI_FALSE; } catch (...) { return JNI_FALSE; }
}
extern "C" JNIEXPORT jbyteArray JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_phonePicture(JNIEnv* env, jclass, jlongArray number) {
    if (number == nullptr || env->GetArrayLength(number) < 1) return nullptr;
    try {
        jlong last = 0;
        env->GetLongArrayRegion(number, 0, 1, &last);
        std::int64_t seen = last;
        jbyteArray out = java_bytes(env, dmcresource::spider::phone::guest().picture(&seen));
        last = seen;
        env->SetLongArrayRegion(number, 0, 1, &last);
        return out;
    } catch (...) { return nullptr; }
}
extern "C" JNIEXPORT jbyteArray JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_phonePhoto(JNIEnv* env, jclass) {
    try { return java_bytes(env, dmcresource::spider::phone::guest().photo()); } catch (...) { return nullptr; }
}
extern "C" JNIEXPORT void JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_phoneTurn(JNIEnv*, jclass, jfloat heading, jfloat elevation, jfloat roll) {
    try { dmcresource::spider::phone::guest().turn(heading, elevation, roll); } catch (...) {}
}
extern "C" JNIEXPORT void JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_phoneRest(JNIEnv*, jclass) {
    try { dmcresource::spider::phone::guest().rest(); } catch (...) {}
}
extern "C" JNIEXPORT void JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_phoneStep(JNIEnv*, jclass, jfloat forward, jfloat right, jfloat up) {
    try { dmcresource::spider::phone::guest().step(forward, right, up); } catch (...) {}
}
extern "C" JNIEXPORT void JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_phoneTouch(JNIEnv* env, jclass, jfloatArray fingers, jfloat width, jfloat height) {
    if (fingers == nullptr) return;
    try {
        std::vector<jfloat> all(static_cast<std::size_t>(env->GetArrayLength(fingers)));
        env->GetFloatArrayRegion(fingers, 0, static_cast<jsize>(all.size()), all.data());
        std::vector<dmcresource::spider::touch::Finger> down;
        for (std::size_t i = 0; i + 2U < all.size(); i += 3U) down.push_back({static_cast<std::int64_t>(all[i]), all[i + 1U], all[i + 2U]});
        dmcresource::spider::phone::guest().touch(down, width, height);
    } catch (...) {}
}
extern "C" JNIEXPORT jobject JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_phoneTools(JNIEnv* env, jclass) {
    try { return menu_object(env, dmcresource::spider::phone::guest().tools()); } catch (...) { return nullptr; }
}
extern "C" JNIEXPORT void JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_phoneTool(JNIEnv*, jclass, jint id) {
    try { dmcresource::spider::phone::guest().tool(id); } catch (...) {}
}

// The phone in a headset (spider/headset.h).
extern "C" JNIEXPORT jobject JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_headsetChoices(JNIEnv* env, jclass) {
    try { return menu_object(env, dmcresource::spider::headset::worn().choices()); } catch (...) { return nullptr; }
}
extern "C" JNIEXPORT void JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_headsetPress(JNIEnv*, jclass, jint id) {
    dmcresource::spider::headset::worn().press(id);
}
extern "C" JNIEXPORT jstring JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_headsetText(JNIEnv* env, jclass) {
    try { return new_utf(env, dmcresource::spider::headset::worn().text().c_str()); } catch (...) { return nullptr; }
}
extern "C" JNIEXPORT void JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_headsetRestore(JNIEnv* env, jclass, jstring text) {
    if (text == nullptr) return;
    if (const char* chars = env->GetStringUTFChars(text, nullptr)) {
        dmcresource::spider::headset::worn().restore(chars);
        env->ReleaseStringUTFChars(text, chars);
    }
}
extern "C" JNIEXPORT jboolean JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_headsetEnter(JNIEnv*, jclass, jlong handle, jint width, jint height, jfloat yaw, jfloat zoom,
                                                           jint render_flags, jfloat pan_x, jfloat pan_y, jfloat room_yaw, jboolean follow,
                                                           jfloat dolly) {
    const SessionLock jni_lock{session_mutex()};
    try {
        return dmcresource::spider::headset::worn().enter(from_handle(handle), width, height, yaw, zoom, static_cast<std::uint32_t>(render_flags),
                                                          view_controls(pan_x, pan_y, room_yaw, follow, dolly)) ? JNI_TRUE : JNI_FALSE;
    } catch (...) { return JNI_FALSE; }
}
extern "C" JNIEXPORT void JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_headsetLeave(JNIEnv*, jclass) { dmcresource::spider::headset::worn().leave(); }
// The sensors', from their own threads: no session, no session lock.
extern "C" JNIEXPORT void JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_headsetTurn(JNIEnv*, jclass, jfloat heading, jfloat elevation, jfloat roll) {
    dmcresource::spider::headset::worn().turn(heading, elevation, roll);
}
extern "C" JNIEXPORT void JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_headsetWalk(JNIEnv*, jclass, jfloat forward, jfloat right, jfloat up) {
    dmcresource::spider::headset::worn().walk(forward, right, up);
}
extern "C" JNIEXPORT jint JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_headsetTap(JNIEnv*, jclass, jint kind) {
    using Headset = dmcresource::spider::headset::Headset;
    return kind < 0 || kind > 2 ? 0 : static_cast<jint>(dmcresource::spider::headset::worn().tap(static_cast<Headset::Tap>(kind)));
}
// A frame for a screen of that size and pixels a millimetre, the motion at
// motion_frame (NaN: as it is): true when it is on the window already.
extern "C" JNIEXPORT jboolean JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_headsetFrame(JNIEnv*, jclass, jlong handle, jint width, jint height, jfloat per_mm_x,
                                                           jfloat per_mm_y, jint render_flags, jfloat motion_frame) {
    const SessionLock jni_lock{session_mutex()};
    Session* session = from_handle(handle);
    if (session == nullptr) return JNI_FALSE;
    try {
        if (std::isfinite(motion_frame)) (void)dmcresource::motion::apply_motion_frame(session, motion_frame);
        const auto image = dmcresource::spider::headset::worn().render(session, {width, height, per_mm_x, per_mm_y},
                                                                       static_cast<std::uint32_t>(render_flags), true);
        dmcresource::frame_profile::frame_done();
        return image.width > 0 && image.pixels.empty() ? JNI_TRUE : JNI_FALSE;
    } catch (...) { return JNI_FALSE; }
}

// One scene with another device (spider/phone_camera.h): `clock` and `view` are
// changed; `said`: {the file to open, a line}. Bits: 1 the view, 2 it flies, 4
// another motion, 8 the clock, 16 the recording's button; above them the look to show, less one.
extern "C" JNIEXPORT jint JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_phoneSync(JNIEnv* env, jclass, jlong handle, jdouble seconds, jstring file, jint look, jint width,
                                                        jint height, jint render_flags, jboolean room, jboolean recording, jfloatArray clock,
                                                        jfloatArray view, jobjectArray said) {
    namespace phone = dmcresource::spider::phone;
    fingers::View held;
    dmcresource::spider::playback::Clock time;
    if (!read_touch_view(env, view, &held) || !read_clock(env, clock, &time)) return 0;
    const SessionLock jni_lock{session_mutex()};
    try {
        phone::Here here{from_handle(handle), to_utf8(env, file), look, width, height, static_cast<std::uint32_t>(render_flags), room == JNI_TRUE,
                         recording == JNI_TRUE, &time, &held, touch_host(handle)};
        const auto changed = phone::sync(seconds, here);
        if (changed.view) (void)write_touch(env, TouchState{}, held, view);
        if (changed.motion || changed.clock) write_clock(env, time, clock);
        if (said != nullptr && env->GetArrayLength(said) >= 2) {
            env->SetObjectArrayElement(said, 0, changed.open.empty() ? nullptr : utf(env, changed.open));
            env->SetObjectArrayElement(said, 1, changed.say.empty() ? nullptr : utf(env, changed.say));
        }
        return (changed.view ? 1 : 0) | (changed.flying ? 2 : 0) | (changed.motion ? 4 : 0) | (changed.clock ? 8 : 0) | (changed.record ? 16 : 0) | ((changed.look + 1) << 8);
    } catch (...) { return 0; }
}

// A button that switches part of the view: `flags[0]`, the render flags, changes.
extern "C" JNIEXPORT jstring JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_pressSwitch(JNIEnv* env, jclass, jlong handle, jint tool, jintArray flags) {
    if (flags == nullptr || env->GetArrayLength(flags) < 1) return nullptr;
    const SessionLock jni_lock{session_mutex()};
    try {
        jint value = 0;
        env->GetIntArrayRegion(flags, 0, 1, &value);
        auto held = static_cast<std::uint32_t>(value);
        const auto line = dmcresource::spider::press_switch(from_handle(handle), static_cast<dmcresource::spider::Tool>(tool), &held);
        value = static_cast<jint>(held);
        env->SetIntArrayRegion(flags, 0, 1, &value);
        return utf(env, line);
    } catch (...) { return nullptr; }
}

// Pictures one after another: {format, quality, shots, taken, wait} (spider/picture_run.h).
extern "C" JNIEXPORT jfloatArray JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_pictureBegin(JNIEnv* env, jclass, jint width, jint height) {
    const auto r = dmcresource::spider::picture::begin(width, height, false);
    const jfloat v[5]{static_cast<jfloat>(r.format), static_cast<jfloat>(r.quality), static_cast<jfloat>(r.shots), static_cast<jfloat>(r.taken), r.wait};
    jfloatArray out = env->NewFloatArray(5);
    if (out != nullptr) env->SetFloatArrayRegion(out, 0, 5, v);
    return out;
}

// Null: nothing yet; "": take one now; else the timer's line.
extern "C" JNIEXPORT jstring JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_pictureAdvance(JNIEnv* env, jclass, jfloatArray run, jfloat seconds) {
    if (run == nullptr || env->GetArrayLength(run) < 5) return nullptr;
    try {
        jfloat v[5]{};
        env->GetFloatArrayRegion(run, 0, 5, v);
        dmcresource::spider::picture::Run r{static_cast<int>(v[0]), static_cast<int>(v[1]), static_cast<int>(v[2]), static_cast<int>(v[3]), v[4]};
        const auto step = dmcresource::spider::picture::advance(&r, seconds);
        v[3] = static_cast<jfloat>(r.taken);
        v[4] = r.wait;
        env->SetFloatArrayRegion(run, 0, 5, v);
        return step.take ? utf(env, std::string{}) : step.line.empty() ? nullptr : utf(env, step.line);
    } catch (...) { return nullptr; }
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_pictureLine(JNIEnv* env, jclass, jint taken, jint shots, jstring saved) {
    try { return utf(env, dmcresource::spider::picture::line({0, 0, shots, taken, 0.0F}, to_utf8(env, saved))); } catch (...) { return nullptr; }
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_tiltCamera(JNIEnv* env, jclass, jint way) {
    try { return utf(env, dmcresource::spider::tilt_camera(way)); } catch (...) { return nullptr; }
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_turnFilter(JNIEnv* env, jclass) {
    try { return utf(env, dmcresource::spider::turn_filter()); } catch (...) { return nullptr; }
}

// The 2D / 3D button (flat_view.h); the session is then shown anew.
extern "C" JNIEXPORT jstring JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_flatView(JNIEnv* env, jclass, jlong handle) {
    const SessionLock jni_lock{session_mutex()};
    try { return utf(env, dmcresource::flat_view::toggle(from_handle(handle))); } catch (...) { return nullptr; }
}

// The Places button of a stage configuration (place_scene.h).
extern "C" JNIEXPORT jstring JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_placesView(JNIEnv* env, jclass, jlong handle) {
    const SessionLock jni_lock{session_mutex()};
    try { return utf(env, dmcresource::place_scene::next_view(from_handle(handle))); } catch (...) { return nullptr; }
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_lightsView(JNIEnv* env, jclass, jlong handle) {
    const SessionLock jni_lock{session_mutex()};
    try { return utf(env, dmcresource::light_scene::next_view(from_handle(handle))); } catch (...) { return nullptr; }
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_lightsStep(JNIEnv* env, jclass, jlong handle, jint way) {
    const SessionLock jni_lock{session_mutex()};
    try { return utf(env, dmcresource::light_scene::step(from_handle(handle), way)); } catch (...) { return nullptr; }
}

// {the view after the step, the message}.
extern "C" JNIEXPORT jobjectArray JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_nextHitboxes(JNIEnv* env, jclass, jlong handle, jint view, jboolean body) {
    const SessionLock jni_lock{session_mutex()};
    try {
        const auto step = body == JNI_TRUE ? dmcresource::spider::toggle_body_collision(from_handle(handle), view)
                                           : dmcresource::spider::next_hitboxes(from_handle(handle), view);
        return utf_array(env, {std::to_string(step.view), step.message});
    } catch (...) { return nullptr; }
}

// The game folder every shell shares (spider/game_library.h). The Java side
// holds its lock around these calls.
namespace {
using dmcresource::spider::GameLibrary;
GameLibrary* library_of(jlong handle) noexcept { return reinterpret_cast<GameLibrary*>(static_cast<std::intptr_t>(handle)); }
// Java's handles are addresses: a volume's file, a path here, becomes a file:// one.
std::string address(const std::string& handle) {
    if (!handle.starts_with('/')) return handle;
    std::string out = "file://";
    for (const char c : handle) {
        const auto byte = static_cast<unsigned char>(c);
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || std::string_view{"/-_.~"}.find(c) != std::string_view::npos) out += c;
        else out += {'%', "0123456789ABCDEF"[byte >> 4U], "0123456789ABCDEF"[byte & 15U]};
    }
    return out;
}
}  // namespace

extern "C" JNIEXPORT jlong JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_libraryNew(JNIEnv*, jclass) {
    try { return static_cast<jlong>(reinterpret_cast<std::intptr_t>(new GameLibrary)); } catch (...) { return 0; }
}

extern "C" JNIEXPORT void JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_libraryFree(JNIEnv*, jclass, jlong library) { delete library_of(library); }

extern "C" JNIEXPORT jboolean JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_libraryAdd(JNIEnv* env, jclass, jlong library, jobjectArray names,
                                                         jobjectArray folders, jobjectArray handles) {
    try {
        if (library == 0 || names == nullptr || folders == nullptr || handles == nullptr) return JNI_FALSE;
        const jsize count = std::min({env->GetArrayLength(names), env->GetArrayLength(folders), env->GetArrayLength(handles)});
        const auto text = [env](jobjectArray array, jsize index) {
            auto* item = static_cast<jstring>(env->GetObjectArrayElement(array, index));
            std::string out = item != nullptr ? to_utf8(env, item) : std::string{};
            if (item != nullptr) env->DeleteLocalRef(item);
            return out;
        };
        for (jsize i = 0; i < count; ++i)
            if (!library_of(library)->add(text(names, i), text(folders, i), text(handles, i))) return JNI_FALSE;
        return JNI_TRUE;
    } catch (...) { return JNI_FALSE; }
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_libraryFind(JNIEnv* env, jclass, jlong library, jstring name, jstring near) {
    try {
        const auto* found = library != 0 ? library_of(library)->find(to_utf8(env, name), to_utf8(env, near)) : nullptr;
        return found != nullptr ? utf(env, address(found->handle)) : nullptr;
    } catch (...) { return nullptr; }
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_libraryGroupTitle(JNIEnv* env, jclass, jint group) {
    try {
        return utf(env, std::string(dmcresource::spider::library_group_title(static_cast<dmcresource::spider::LibraryGroup>(group))));
    } catch (...) { return nullptr; }
}

extern "C" JNIEXPORT jobjectArray JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_libraryGroup(JNIEnv* env, jclass, jlong library, jint group) {
    try {
        std::vector<std::string> out;
        if (library != 0)
            for (const auto* file : library_of(library)->group(static_cast<dmcresource::spider::LibraryGroup>(group)))
                out.insert(out.end(), {file->name, file->label, address(file->handle)});
        return utf_array(env, out);
    } catch (...) { return nullptr; }
}

extern "C" JNIEXPORT jobjectArray JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_libraryCompanions(JNIEnv* env, jclass, jlong library, jstring opened, jstring near) {
    try {
        std::vector<std::string> out;
        if (library != 0)
            for (const auto& entry : library_of(library)->companions(to_utf8(env, opened), to_utf8(env, near)))
                out.insert(out.end(), {entry.role, entry.file, entry.label, entry.start ? "1" : "0", address(entry.handle)});
        return utf_array(env, out);
    } catch (...) { return nullptr; }
}

// NBZ volumes in place (spider/game_volume.h).
extern "C" JNIEXPORT void JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_volumeCache(JNIEnv* env, jclass, jstring folder) {
    try { dmcresource::spider::volume::set_cache(to_utf8(env, folder)); } catch (...) {}
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_volumeIs(JNIEnv* env, jclass, jstring name) {
    try { return dmcresource::spider::volume::is_volume(to_utf8(env, name)) ? JNI_TRUE : JNI_FALSE; } catch (...) { return JNI_FALSE; }
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_volumeFetch(JNIEnv* env, jclass, jstring path) {
    try {
        std::string why;
        return dmcresource::spider::volume::fetch(to_utf8(env, path), &why) ? nullptr : utf(env, why);
    } catch (...) { return utf(env, std::string{"The file could not be read from its volume."}); }
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_volumeHome(JNIEnv* env, jclass, jstring path) {
    try { return utf(env, dmcresource::spider::volume::home(to_utf8(env, path))); } catch (...) { return nullptr; }
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_libraryAddVolume(JNIEnv* env, jclass, jlong library, jstring name, jstring folder, jint descriptor) {
    try {
        if (library == 0) return JNI_FALSE;
        const std::string title = to_utf8(env, name), place = to_utf8(env, folder);
        std::string why;
        const auto opened = dmcresource::spider::volume::open_descriptor(descriptor, title, place, &why);
        return library_of(library)->add_volume(title, place, opened.get(), why) ? JNI_TRUE : JNI_FALSE;
    } catch (...) { return JNI_FALSE; }
}

extern "C" JNIEXPORT jobjectArray JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_libraryVolumes(JNIEnv* env, jclass, jlong library) {
    try {
        std::vector<std::string> out;
        if (library != 0)
            for (const auto& line : library_of(library)->volume_lines()) out.insert(out.end(), {line.title, line.detail});
        return utf_array(env, out);
    } catch (...) { return nullptr; }
}

// How many files have the words, then title, detail and handle of the first `limit`.
extern "C" JNIEXPORT jobjectArray JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_librarySearch(JNIEnv* env, jclass, jlong library, jstring words, jint limit) {
    try {
        std::vector<std::string> out{"0"};
        if (library != 0) {
            std::size_t total = 0;
            for (const auto& line : library_of(library)->search(to_utf8(env, words), static_cast<std::size_t>(std::max(0, limit)), &total))
                out.insert(out.end(), {line.title, line.detail, address(line.handle)});
            out[0] = std::to_string(total);
        }
        return utf_array(env, out);
    } catch (...) { return nullptr; }
}

// What is put on around the opened character (spider/orb_weaver.h). One lives as
// long as the activity; offer runs on a worker, the rest on the UI thread.
namespace {
using dmcresource::spider::OrbWeaver;
OrbWeaver* web_of(jlong handle) noexcept { return reinterpret_cast<OrbWeaver*>(static_cast<std::intptr_t>(handle)); }
template <class Step>
jboolean weave_step(jlong web, Step step) noexcept {
    try { return web != 0 && step(*web_of(web)) ? JNI_TRUE : JNI_FALSE; } catch (...) { return JNI_FALSE; }
}
}  // namespace

extern "C" JNIEXPORT jlong JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_weaveNew(JNIEnv*, jclass) {
    try { return static_cast<jlong>(reinterpret_cast<std::intptr_t>(new OrbWeaver)); } catch (...) { return 0; }
}

extern "C" JNIEXPORT void JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_weaveFree(JNIEnv*, jclass, jlong web) { delete web_of(web); }

extern "C" JNIEXPORT void JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_weaveOpen(JNIEnv* env, jclass, jlong web, jstring name, jstring handle) {
    (void)weave_step(web, [&](OrbWeaver& w) { return w.open(to_utf8(env, name), to_utf8(env, handle)), true; });
}

// The kit, seven strings each: title, label, file, "1" = starts with it, "1" = devil trigger, "1" = on, handle or "".
extern "C" JNIEXPORT jobjectArray JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_weaveOffer(JNIEnv* env, jclass, jlong web, jlong library, jstring near) {
    try {
        std::vector<std::string> out;
        if (web != 0 && library != 0)
            for (const auto& row : web_of(web)->offer(*library_of(library), to_utf8(env, near)))
                out.insert(out.end(), {row.title, row.pac.label, row.pac.file, row.pac.start ? "1" : "0", row.dt ? "1" : "0",
                                       row.on ? "1" : "0", address(row.pac.handle)});
        return utf_array(env, out);
    } catch (...) { return nullptr; }
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_weaveStart(JNIEnv* env, jclass, jlong web) {
    (void)env;
    return weave_step(web, [&](OrbWeaver& w) { return w.start(); });
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_weaveWhole(JNIEnv* env, jclass, jlong web) {
    (void)env;
    return weave_step(web, [&](OrbWeaver& w) { return w.whole(); });
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_weaveToggle(JNIEnv* env, jclass, jlong web, jstring file) {
    (void)env;
    return weave_step(web, [&](OrbWeaver& w) { return w.toggle(to_utf8(env, file)); });
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_weaveAdd(JNIEnv* env, jclass, jlong web, jstring name, jstring handle) {
    (void)env;
    return weave_step(web, [&](OrbWeaver& w) { return w.add(to_utf8(env, name), to_utf8(env, handle)); });
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_weaveLook(JNIEnv* env, jclass, jlong web, jint look) {
    (void)env;
    return weave_step(web, [&](OrbWeaver& w) { return w.look(look); });
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_weaveStep(JNIEnv* env, jclass, jlong web, jint by) {
    (void)env;
    return weave_step(web, [&](OrbWeaver& w) { return w.step_look(by); });
}

extern "C" JNIEXPORT void JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_weaveSettle(JNIEnv*, jclass, jlong web) {
    (void)weave_step(web, [](OrbWeaver& w) { return w.settle(), true; });
}

extern "C" JNIEXPORT void JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_weaveRefuse(JNIEnv* env, jclass, jlong web, jstring unreadable) {
    (void)weave_step(web, [&](OrbWeaver& w) { return w.refuse(to_utf8(env, unreadable)), true; });
}

// {title, a line for the user or "", then name and handle of every PAC, the body first}.
extern "C" JNIEXPORT jobjectArray JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_weaveState(JNIEnv* env, jclass, jlong web) {
    try {
        if (web == 0) return nullptr;
        const OrbWeaver& w = *web_of(web);
        std::vector<std::string> out{w.title(), w.says()};
        for (const auto& pac : w.pacs()) out.insert(out.end(), {pac.name, address(pac.handle)});
        return utf_array(env, out);
    } catch (...) { return nullptr; }
}

extern "C" JNIEXPORT jint JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_weaveLookNow(JNIEnv*, jclass, jlong web) { return web != 0 ? web_of(web)->look() : 0; }

// A character's PACs, four strings each: kind ("weapon", "motions", "dt"),
// file name, label, "1" when the character starts with it.
extern "C" JNIEXPORT jobjectArray JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_characterKit(JNIEnv* env, jclass, jstring archive) {
    try {
        std::vector<std::string> out;
        for (const auto& entry : dmcresource::motion::character_kit(to_utf8(env, archive))) {
            out.push_back(entry.kind);
            out.push_back(entry.file);
            out.push_back(entry.label);
            out.push_back(entry.start ? "1" : "0");
        }
        return utf_array(env, out);
    } catch (...) { return nullptr; }
}

// The model's textures as {"width x height", name of the picture over it or ""} pairs.
extern "C" JNIEXPORT jobjectArray JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_textureSlots(JNIEnv* env, jclass, jlong handle) {
    const SessionLock jni_lock{session_mutex()};
    try {
        std::vector<std::string> out;
        for (const auto& slot : dmcresource::texture_slots(from_handle(handle))) {
            out.push_back(std::to_string(slot.width) + " x " + std::to_string(slot.height));
            out.push_back(slot.overridden ? slot.override_name : std::string{});
        }
        return utf_array(env, out);
    } catch (...) { return nullptr; }
}

// {width, height, ARGB pixels...} of a texture, at most max_side a side (0: as
// it is); `original`: the file's own, whatever lies over it.
extern "C" JNIEXPORT jintArray JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_texturePixels(JNIEnv* env, jclass, jlong handle, jint slot, jint max_side, jboolean original) {
    const SessionLock jni_lock{session_mutex()};
    try {
        if (slot < 0) return nullptr;
        const auto image = dmcresource::texture_image(from_handle(handle), static_cast<std::size_t>(slot),
                                                      static_cast<std::uint32_t>(std::max(0, static_cast<int>(max_side))),
                                                      original == JNI_TRUE);
        if (!image.available()) return nullptr;
        const std::size_t count = static_cast<std::size_t>(image.width) * image.height;
        std::vector<int> out;
        out.reserve(count + 2U);
        out.push_back(static_cast<int>(image.width));
        out.push_back(static_cast<int>(image.height));
        for (std::size_t i = 0; i < count; ++i) {
            const auto* p = image.rgba8.data() + i * 4U;
            out.push_back(static_cast<int>((std::uint32_t{p[3]} << 24U) | (std::uint32_t{p[0]} << 16U) |
                                           (std::uint32_t{p[1]} << 8U) | p[2]));
        }
        return int_array(env, out);
    } catch (...) { return nullptr; }
}

// A PNG or DDS of the user's over a texture (nothing is written); the line to show.
extern "C" JNIEXPORT jstring JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_overrideTexture(JNIEnv* env, jclass, jlong handle, jint slot, jint fd, jstring filename) {
    if (fd < 0 || slot < 0) return new_utf(env, "Could not read the picture.");
    ReadOnlyMap mapped(fd);
    if (!mapped.valid()) return new_utf(env, "Could not read the picture.");
    try {
        const std::string name = to_utf8(env, filename);
        std::string error;
        auto image = dmcresource::decode_texture_file(std::span<const std::uint8_t>{mapped.data(), mapped.size()}, &error);
        if (!image) return new_utf(env, (name + ": " + error + ".").c_str());
        const std::string size = std::to_string(image->width) + " x " + std::to_string(image->height);
        const SessionLock jni_lock{session_mutex()};
        const bool done = dmcresource::override_texture(from_handle(handle), static_cast<std::size_t>(slot),
                                                        std::move(*image), name);
        return new_utf(env, (done ? "Texture #" + std::to_string(slot) + " shows " + name + " (" + size + "); nothing is written."
                                  : "No texture #" + std::to_string(slot) + " here.").c_str());
    } catch (...) { return new_utf(env, "The picture could not be used."); }
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_restoreTexture(JNIEnv*, jclass, jlong handle, jint slot) {
    const SessionLock jni_lock{session_mutex()};
    try {
        return slot >= 0 && dmcresource::restore_texture(from_handle(handle), static_cast<std::size_t>(slot)) ? JNI_TRUE : JNI_FALSE;
    } catch (...) { return JNI_FALSE; }
}

// Which bodies of a character collision are drawn: 1 hit, 2 hurt, 4 push.
extern "C" JNIEXPORT jstring JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_selectCollisionRoles(JNIEnv* env, jclass, jlong handle, jint roles) {
    const SessionLock jni_lock{session_mutex()};
    try {
        auto* session = from_handle(handle);
        if (!dmcresource::collision::select_collision_roles(session, static_cast<std::uint8_t>(roles & 0x7))) return new_utf(env, "");
        return new_utf(env, dmcresource::collision::describe_collision_selection(*session).c_str());
    } catch (...) { return new_utf(env, ""); }
}

// The ⋮ menu (spider/companion_menu.h). CompanionMenu(NativeMenu shortcuts,
// NativeMenu rows, NativeMenu more, int[] dimmed, NativeMenu stageOps,
// int[] stageOpsReady).
extern "C" JNIEXPORT jobject JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_companionMenu(
        JNIEnv* env, jclass, jlong handle, jboolean root_scene, jboolean assembled_pac_source,
        jboolean stage_source, jboolean room_loaded, jboolean room_shown, jboolean recording) {
    const SessionLock jni_lock{session_mutex()};
    try {
        const auto menu = dmcresource::spider::actions::companion_menu(
            from_handle(handle), {.root_scene = root_scene == JNI_TRUE,
                                  .assembled_pac_source = assembled_pac_source == JNI_TRUE,
                                  .stage_source = stage_source == JNI_TRUE,
                                  .room_loaded = room_loaded == JNI_TRUE,
                                  .room_shown = room_shown == JNI_TRUE,
                                  .recording = recording == JNI_TRUE,
                                  .stage_sounds = true,
                                  .headset = true,
                                  .files_button = true});
        jclass type = env->FindClass("com/dmcrengine/nativeviewer/CompanionMenu");
        if (type == nullptr) return nullptr;
        jmethodID make = env->GetMethodID(
            type, "<init>",
            "(Lcom/dmcrengine/nativeviewer/NativeMenu;Lcom/dmcrengine/nativeviewer/NativeMenu;"
            "Lcom/dmcrengine/nativeviewer/NativeMenu;[ILcom/dmcrengine/nativeviewer/NativeMenu;[I[I)V");
        if (make == nullptr) return nullptr;
        stage_actions::Menu shortcuts{.title = {}, .message = {}, .items = menu.shortcuts};
        stage_actions::Menu rows{.title = {}, .message = {}, .items = menu.rows};
        stage_actions::Menu more{.title = {}, .message = {}, .items = menu.more};
        stage_actions::Menu ops{.title = {}, .message = {}, .items = menu.stage_ops};
        return env->NewObject(type, make, menu_object(env, shortcuts), menu_object(env, rows),
                              menu_object(env, more), int_array(env, menu.dimmed), menu_object(env, ops),
                              int_array(env, menu.stage_ops_ready), int_array(env, menu.stage_ops_warn));
    } catch (...) { return nullptr; }
}

// The base room's four archives (Settings), as a CompanionMenu with only
// its stage ops.
extern "C" JNIEXPORT jobject JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_baseRoomMenu(JNIEnv* env, jclass, jboolean room_loaded) {
    const SessionLock jni_lock{session_mutex()};
    try {
        const auto menu = dmcresource::spider::actions::base_room_menu(
            {.root_scene = true, .room_loaded = room_loaded == JNI_TRUE, .room_shown = true, .stage_sounds = true});
        jclass type = env->FindClass("com/dmcrengine/nativeviewer/CompanionMenu");
        if (type == nullptr) return nullptr;
        jmethodID make = env->GetMethodID(
            type, "<init>",
            "(Lcom/dmcrengine/nativeviewer/NativeMenu;Lcom/dmcrengine/nativeviewer/NativeMenu;"
            "Lcom/dmcrengine/nativeviewer/NativeMenu;[ILcom/dmcrengine/nativeviewer/NativeMenu;[I[I)V");
        if (make == nullptr) return nullptr;
        stage_actions::Menu none{};
        stage_actions::Menu ops{.title = {}, .message = {}, .items = menu.stage_ops};
        return env->NewObject(type, make, menu_object(env, none), menu_object(env, none), menu_object(env, none),
                              int_array(env, {}), menu_object(env, ops), int_array(env, menu.stage_ops_ready),
                              int_array(env, menu.stage_ops_warn));
    } catch (...) { return nullptr; }
}

extern "C" JNIEXPORT jobject JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_runCompanionAction(JNIEnv* env, jclass, jlong handle, jint id) {
    const SessionLock jni_lock{session_mutex()};
    std::unique_ptr<Session> opened;
    const auto outcome = dmcresource::spider::actions::run_companion_action(from_handle(handle), id, &opened);
    return outcome_object(env, outcome, opened ? to_handle(opened.release()) : 0);
}

// The picture a session exports: {width, height}, chosen by the core.
extern "C" JNIEXPORT jintArray JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_exportImageSize(JNIEnv* env, jclass, jlong handle) {
    const SessionLock jni_lock{session_mutex()};
    const auto [width, height] = stage_actions::export_image_size(from_handle(handle));
    return int_array(env, {width, height});
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_renderExportImage(JNIEnv* env, jclass, jlong handle, jobject target) {
    const SessionLock jni_lock{session_mutex()};
    try {
        return image_to_bitmap(env, target, stage_actions::render_export_image(from_handle(handle))) ? JNI_TRUE
                                                                                                     : JNI_FALSE;
    } catch (...) { return JNI_FALSE; }
}

// HITS sources of a stage scene session (its own collision view).
extern "C" JNIEXPORT jint JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_roomSpotCount(JNIEnv*, jclass) {
    const auto room = dmcresource::stage_room::current();
    return room ? static_cast<jint>(room->spots.size()) : 0;
}

// The base room's next place for the model (spider next_base_spot): the
// configuration's next spawn point, else the next floor spot, as
// "<spawn|floor>\t<index>\t<count>\t<title>"; empty when there is none.
extern "C" JNIEXPORT jstring JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_nextBaseSpot(JNIEnv* env, jclass) {
    try {
        const auto next = dmcresource::spider::actions::next_base_spot();
        if (next.index < 0) return new_utf(env, "");
        const auto text = std::string{next.spawn ? "spawn" : "floor"} + "\t" + std::to_string(next.index) + "\t" +
                          std::to_string(next.count) + "\t" + next.title;
        return new_utf(env, text.c_str());
    } catch (...) { return new_utf(env, ""); }
}

extern "C" JNIEXPORT jint JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_roomCollisionSourceCount(JNIEnv*, jclass) {
    const auto room = dmcresource::stage_room::current();
    return room ? static_cast<jint>(room->collision_sources.size()) : 0;
}

extern "C" JNIEXPORT jintArray JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_collisionAttackIds(
        JNIEnv* env, jclass, jlong handle) {
    const SessionLock jni_lock{session_mutex()};
    try {
        const auto* session = from_handle(handle);
        const auto ids = session != nullptr ? dmcresource::collision::collision_attack_ids(*session)
                                            : std::vector<int>{};
        auto out = env->NewIntArray(static_cast<jsize>(ids.size()));
        if (out != nullptr && !ids.empty()) {
            env->SetIntArrayRegion(out, 0, static_cast<jsize>(ids.size()),
                                   reinterpret_cast<const jint*>(ids.data()));
        }
        return out;
    } catch (...) { return nullptr; }
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_selectCollisionAttack(
        JNIEnv* env, jclass, jlong handle, jint attack) {
    const SessionLock jni_lock{session_mutex()};
    try {
        auto* session = from_handle(handle);
        if (!dmcresource::collision::select_collision_attack(session, attack)) return new_utf(env, "");
        return new_utf(env, dmcresource::collision::describe_collision_selection(*session).c_str());
    } catch (...) { return new_utf(env, ""); }
}

extern "C" JNIEXPORT jobjectArray JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_classEventNames(
        JNIEnv* env, jclass, jlong handle) {
    const SessionLock jni_lock{session_mutex()};
    try {
        const auto names = dmcresource::motion::class_event_names(from_handle(handle));
        jclass string_class = env->FindClass("java/lang/String");
        if (string_class == nullptr) return nullptr;
        jobjectArray out = env->NewObjectArray(static_cast<jsize>(names.size()), string_class, nullptr);
        if (out == nullptr) return nullptr;
        for (std::size_t index = 0U; index < names.size(); ++index) {
            jstring value = new_utf(env, names[index]);
            if (value == nullptr) return nullptr;
            env->SetObjectArrayElement(out, static_cast<jsize>(index), value);
            env->DeleteLocalRef(value);
        }
        return out;
    } catch (...) { return nullptr; }
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_triggerClassEvent(
        JNIEnv*, jclass, jlong handle, jint index) {
    const SessionLock jni_lock{session_mutex()};
    if (index < 0) return JNI_FALSE;
    return dmcresource::motion::trigger_class_event(from_handle(handle), static_cast<std::size_t>(index))
        ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jlong JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_assemblePacs(
        JNIEnv* env, jclass, jlongArray handles, jobjectArray names, jint enemy_variant) {
    const SessionLock jni_lock{session_mutex()};
    if (handles == nullptr || names == nullptr) return 0;
    const jsize count = env->GetArrayLength(handles);
    if (count < 1 || env->GetArrayLength(names) != count) return 0;
    try {
        std::vector<jlong> raw(static_cast<std::size_t>(count));
        env->GetLongArrayRegion(handles, 0, count, raw.data());
        if (env->ExceptionCheck()) return 0;
        std::vector<const Session*> archives;
        std::vector<std::string> owned_names;
        for (jsize index = 0; index < count; ++index) {
            const Session* archive = from_handle(raw[static_cast<std::size_t>(index)]);
            if (archive == nullptr) return 0;
            archives.push_back(archive);
            jstring value = static_cast<jstring>(env->GetObjectArrayElement(names, index));
            if (env->ExceptionCheck()) return 0;
            owned_names.push_back(to_utf8(env, value));
            if (value != nullptr) env->DeleteLocalRef(value);
        }
        std::vector<std::string_view> views(owned_names.begin(), owned_names.end());
        return to_handle(dmcresource::pac_assembly::assemble_archives(
            archives, views, nullptr,
            static_cast<std::size_t>(enemy_variant < 0 ? 0 : enemy_variant)).release());
    } catch (...) { return 0; }
}

// Selectable positions of an archive (em000.pac enemy classes and weapons,
// em028.pac dress states); empty when the archive has only one look.
extern "C" JNIEXPORT jobjectArray JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_archiveVariantNames(
        JNIEnv* env, jclass, jstring archive_name) {
    const SessionLock jni_lock{session_mutex()};
    try {
        const auto name = to_utf8(env, archive_name);
        const auto variants = dmcresource::motion::archive_variants(name);
        jclass string_class = env->FindClass("java/lang/String");
        if (string_class == nullptr) return nullptr;
        jobjectArray out = env->NewObjectArray(static_cast<jsize>(variants.size()),
                                               string_class, nullptr);
        if (out == nullptr) return nullptr;
        for (std::size_t index = 0U; index < variants.size(); ++index) {
            jstring value = new_utf(env, variants[index].label.c_str());
            if (value == nullptr) return nullptr;
            env->SetObjectArrayElement(out, static_cast<jsize>(index), value);
            env->DeleteLocalRef(value);
        }
        return out;
    } catch (...) { return nullptr; }
}

// What the opened file is, in one plain line (spider/about.h).
extern "C" JNIEXPORT jstring JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_aboutLine(JNIEnv* env, jclass, jlong handle, jstring name) {
    const SessionLock jni_lock{session_mutex()};
    try { return utf(env, dmcresource::spider::about_line(from_handle(handle), to_utf8(env, name))); } catch (...) { return nullptr; }
}

// The open file against the one of a descriptor (preflight.h compare), as text.
extern "C" JNIEXPORT jstring JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_compareWith(JNIEnv* env, jclass, jlong handle, jint fd, jstring filename) {
    const SessionLock jni_lock{session_mutex()};
    try {
        ReadOnlyMap mapped(fd);
        if (!mapped.valid()) return nullptr;
        return utf(env, dmcresource::preflight::compare_with(from_handle(handle), to_utf8(env, filename), {mapped.data(), mapped.size()}));
    } catch (...) { return nullptr; }
}

// The bytes of the open file and what each of them is (file_map.h page_words, find_words).
extern "C" JNIEXPORT jobjectArray JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_bytesPage(JNIEnv* env, jclass, jlong handle, jlong at, jint part, jint rows, jint per_row) {
    const SessionLock jni_lock{session_mutex()};
    try {
        const auto words = dmcresource::file_map::page_words(from_handle(handle), static_cast<std::uint64_t>(std::max<jlong>(at, 0)), part, rows, per_row);
        jobjectArray out = env->NewObjectArray(static_cast<jsize>(words.size()), env->FindClass("java/lang/String"), nullptr);
        for (std::size_t i = 0; out != nullptr && i < words.size(); ++i) {
            jstring text = utf(env, words[i]);
            env->SetObjectArrayElement(out, static_cast<jsize>(i), text);
            env->DeleteLocalRef(text);
        }
        return out;
    } catch (...) { return nullptr; }
}
extern "C" JNIEXPORT jobjectArray JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_bytesFind(JNIEnv* env, jclass, jlong handle, jstring wanted, jlong from) {
    const SessionLock jni_lock{session_mutex()};
    try {
        const auto words = dmcresource::file_map::find_words(from_handle(handle), to_utf8(env, wanted), static_cast<std::uint64_t>(std::max<jlong>(from, 0)));
        jobjectArray out = env->NewObjectArray(static_cast<jsize>(words.size()), env->FindClass("java/lang/String"), nullptr);
        for (std::size_t i = 0; out != nullptr && i < words.size(); ++i) env->SetObjectArrayElement(out, static_cast<jsize>(i), utf(env, words[i]));
        return out;
    } catch (...) { return nullptr; }
}
extern "C" JNIEXPORT jstring JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_fileMap(JNIEnv* env, jclass, jlong handle) {
    const SessionLock jni_lock{session_mutex()};
    try { return utf(env, dmcresource::file_map::session_text(from_handle(handle))); } catch (...) { return nullptr; }
}

// The file check (preflight.h), as text.
extern "C" JNIEXPORT jstring JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_preflight(JNIEnv* env, jclass, jlong handle) {
    const SessionLock jni_lock{session_mutex()};
    try { return utf(env, dmcresource::preflight::text(dmcresource::preflight::check(from_handle(handle)))); } catch (...) { return nullptr; }
}

// File health of the session's file (file_health.h): "<level>\n<report>",
// level 0 fine, 1 notice (orange), 2 problem (red).
extern "C" JNIEXPORT jstring JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_fileHealth(
        JNIEnv* env, jclass, jlong handle, jstring filename) {
    const SessionLock jni_lock{session_mutex()};
    const Session* session = from_handle(handle);
    if (session == nullptr) return new_utf(env, "0\n");
    try {
        const auto report = dmcresource::file_health::session_report(*session);
        const auto text = std::to_string(static_cast<int>(report.worst())) + "\n" +
                          dmcresource::file_health::format(to_utf8(env, filename), report);
        return new_utf(env, text.c_str());
    } catch (...) { return new_utf(env, "0\n"); }
}

// ---- Texture format change (Spider texture re-encode action) ----

namespace {

std::string& last_reencode_detail() noexcept {
    static std::string detail;
    return detail;
}

jobjectArray to_string_array(JNIEnv* env, const std::vector<std::string>& values) {
    jclass string_class = env->FindClass("java/lang/String");
    if (string_class == nullptr) return nullptr;
    jobjectArray out = env->NewObjectArray(static_cast<jsize>(values.size()), string_class, nullptr);
    if (out == nullptr) return nullptr;
    for (std::size_t i = 0U; i < values.size(); ++i) {
        jstring s = new_utf(env, values[i].c_str());
        env->SetObjectArrayElement(out, static_cast<jsize>(i), s);
        if (s != nullptr) env->DeleteLocalRef(s);
    }
    return out;
}

}  // namespace

extern "C" JNIEXPORT jobjectArray JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_textureFormatNames(JNIEnv* env, jclass) {
    try {
        std::vector<std::string> names;
        for (const auto& c : dmcresource::spider::actions::texture_format_choices()) names.push_back(c.name);
        return to_string_array(env, names);
    } catch (...) { return nullptr; }
}

extern "C" JNIEXPORT jobjectArray JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_textureFormatLabels(JNIEnv* env, jclass) {
    try {
        std::vector<std::string> labels;
        for (const auto& c : dmcresource::spider::actions::texture_format_choices()) labels.push_back(c.label);
        return to_string_array(env, labels);
    } catch (...) { return nullptr; }
}

// Opens the re-encoded result as a new session (0 on failure; the reason,
// naming the failed Spider step, is in reencodeTexturesDetail()). A session
// opened from a PAC slot rebuilds its PAC natively (Black Widow
// ReencodeRebuildsContainer); the shell passes nothing about containers.
extern "C" JNIEXPORT jlong JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_reencodeTextures(
        JNIEnv* env, jclass, jlong handle, jstring format, jboolean force_dx10) {
    const SessionLock jni_lock{session_mutex()};
    try {
        const Session* target = from_handle(handle);
        std::string detail;
        auto result = dmcresource::spider::actions::reencode_textures(
            target, to_utf8(env, format), force_dx10 == JNI_TRUE, &detail);
        last_reencode_detail() = detail;
        return result ? to_handle(result.release()) : 0;
    } catch (...) {
        return 0;
    }
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_reencodeTexturesDetail(JNIEnv* env, jclass) {
    const SessionLock jni_lock{session_mutex()};
    try {
        return new_utf(env, last_reencode_detail().c_str());
    } catch (...) { return new_utf(env, ""); }
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_sourceFileName(JNIEnv* env, jclass, jlong handle) {
    const SessionLock jni_lock{session_mutex()};
    const Session* session = from_handle(handle);
    try {
        return new_utf(env, session != nullptr ? session->source_name.c_str() : "");
    } catch (...) { return new_utf(env, ""); }
}

// Writes the session's file (an authored result) to a writable descriptor.
extern "C" JNIEXPORT jboolean JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_writeSource(JNIEnv*, jclass, jlong handle, jint fd) {
    const SessionLock jni_lock{session_mutex()};
    const Session* session = from_handle(handle);
    if (session == nullptr || !session->authored || session->source_bytes == nullptr || fd < 0) return JNI_FALSE;
    const auto& bytes = *session->source_bytes;
    std::size_t written = 0U;
    while (written < bytes.size()) {
        const auto n = ::write(fd, bytes.data() + written, bytes.size() - written);
        if (n <= 0) return JNI_FALSE;
        written += static_cast<std::size_t>(n);
    }
    // A file that was longer keeps its old tail unless it is cut; a pipe or a
    // provider stream cannot be cut and has no tail.
    struct stat info{};
    const bool regular = ::fstat(fd, &info) == 0 && S_ISREG(info.st_mode);
    if (regular && ::ftruncate(fd, static_cast<off_t>(bytes.size())) != 0) return JNI_FALSE;
    return JNI_TRUE;
}

// ---- Renderer: GPU (OpenGL ES 3 on the device's graphics chip) or CPU.

namespace {
// The backend is registered when the library loads; its EGL context is made
// on the first frame drawn.
const bool g_gles_backend_installed = (dmcviewer::install_gles_view_backend(), true);
}  // namespace

// The view's window surface the GPU shows frames on (null: none). Returns
// once the backend has let go of the one before.
extern "C" JNIEXPORT void JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_setPresentSurface(JNIEnv* env, jclass, jobject surface) {
    (void)g_gles_backend_installed;
    auto* backend = dmcresource::gpu_view_backend();
    if (backend == nullptr) return;
    ANativeWindow* window = surface != nullptr ? ANativeWindow_fromSurface(env, surface) : nullptr;
    backend->set_window(window);
}

// ---- Settings (spider/viewer_settings.h): the core writes the rows and
// says what the stored values mean; the shell draws and stores them.

namespace {

namespace viewer_settings = dmcresource::spider::settings;

viewer_settings::Stored stored_settings(JNIEnv* env, jobjectArray keys, jfloatArray values) {
    viewer_settings::Stored stored;
    if (keys == nullptr || values == nullptr) return stored;
    const jsize count = std::min(env->GetArrayLength(keys), env->GetArrayLength(values));
    std::vector<jfloat> raw(static_cast<std::size_t>(count));
    if (count > 0) env->GetFloatArrayRegion(values, 0, count, raw.data());
    for (jsize index = 0; index < count; ++index) {
        auto* key = static_cast<jstring>(env->GetObjectArrayElement(keys, index));
        stored.keys.push_back(to_utf8(env, key));
        stored.values.push_back(raw[static_cast<std::size_t>(index)]);
        if (key != nullptr) env->DeleteLocalRef(key);
    }
    return stored;
}

}  // namespace

// SettingRow[]: SettingRow(String key, String section, String label,
// int control, int storage, String[] choices, float[] values, float fallback,
// String hint, boolean renderNow, boolean roomOnly). `describe_device` asks
// the GPU for its limits and frame counts (the Settings window); without it
// no GPU context is made (applying the stored settings at start).
extern "C" JNIEXPORT jobjectArray JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_settingsSchema(JNIEnv* env, jclass, jboolean describe_device) {
    try {
        (void)g_gles_backend_installed;
        const auto rows = viewer_settings::viewer_settings(
            describe_device == JNI_TRUE ? viewer_settings::current_capabilities() : viewer_settings::Capabilities{});
        jclass type = env->FindClass("com/dmcrengine/nativeviewer/SettingRow");
        if (type == nullptr) return nullptr;
        jmethodID make = env->GetMethodID(type, "<init>",
            "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;II[Ljava/lang/String;[FFLjava/lang/String;ZZ)V");
        if (make == nullptr) return nullptr;
        jobjectArray out = env->NewObjectArray(static_cast<jsize>(rows.size()), type, nullptr);
        if (out == nullptr) return nullptr;
        for (std::size_t index = 0; index < rows.size(); ++index) {
            const auto& row = rows[index];
            jfloatArray values = env->NewFloatArray(static_cast<jsize>(row.values.size()));
            if (values == nullptr) return nullptr;
            if (!row.values.empty()) {
                env->SetFloatArrayRegion(values, 0, static_cast<jsize>(row.values.size()), row.values.data());
            }
            // One frame per row: its strings and arrays go when the row is stored.
            if (env->PushLocalFrame(16) != 0) return nullptr;
            jobject item = env->NewObject(type, make, utf(env, row.key), utf(env, row.section), utf(env, row.label),
                                          static_cast<jint>(row.control), static_cast<jint>(row.storage),
                                          utf_array(env, row.choices), values, static_cast<jfloat>(row.fallback),
                                          utf(env, row.hint), row.render_now ? JNI_TRUE : JNI_FALSE,
                                          row.room_only ? JNI_TRUE : JNI_FALSE);
            item = env->PopLocalFrame(item);
            if (item == nullptr) return nullptr;
            env->SetObjectArrayElement(out, static_cast<jsize>(index), item);
            env->DeleteLocalRef(item);
            env->DeleteLocalRef(values);
        }
        return out;
    } catch (...) { return nullptr; }
}

// The choice each stored value selects, one per key.
extern "C" JNIEXPORT jintArray JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_settingsSelection(JNIEnv* env, jclass, jobjectArray keys,
                                                                jfloatArray values) {
    try {
        const auto stored = stored_settings(env, keys, values);
        const auto rows = viewer_settings::viewer_settings({});
        std::vector<int> chosen;
        for (std::size_t index = 0; index < stored.keys.size(); ++index) {
            int pick = 0;
            for (const auto& row : rows) {
                if (row.key == stored.keys[index]) {
                    pick = static_cast<int>(viewer_settings::selected_choice(row, stored.values[index]));
                }
            }
            chosen.push_back(pick);
        }
        return int_array(env, chosen);
    } catch (...) { return nullptr; }
}

// Sets the core's GPU state from the stored values and returns the view's
// part: {render flags, max side, frame ms, speed in thousandths, shadows,
// fast preview, mesh line, collision line}.
extern "C" JNIEXPORT jintArray JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_applySettings(JNIEnv* env, jclass, jobjectArray keys,
                                                            jfloatArray values) {
    try {
        (void)g_gles_backend_installed;
        const auto applied = viewer_settings::apply_settings(stored_settings(env, keys, values));
        return int_array(env, {static_cast<int>(applied.render_flags), applied.max_side, applied.frame_ms,
                               static_cast<int>(std::lround(applied.speed * 1000.0F)), applied.shadows ? 1 : 0,
                               applied.fast_preview ? 1 : 0, applied.mesh_line, applied.collision_line});
    } catch (...) { return nullptr; }
}

// What a benchmark ran with, from the stored values.
extern "C" JNIEXPORT jstring JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_benchmarkSettings(JNIEnv* env, jclass, jobjectArray keys,
                                                                jfloatArray values) {
    try {
        return utf(env, viewer_settings::benchmark_summary(
                            viewer_settings::resolve(stored_settings(env, keys, values))));
    } catch (...) { return utf(env, ""); }
}

// ---- Frame buffers in native memory ------------------------------------------
//
// ByteBuffer.allocateDirect lives in the Java heap on Android (a non-movable
// array), whose limit two 8K frames (2 x ~120 MB) exceed, so the viewer kept
// falling back to 6K. These buffers come from the native heap instead; the
// view frees each one exactly once when it is no longer in use.

extern "C" JNIEXPORT jobject JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_allocateFrameBuffer(JNIEnv* env, jclass, jlong bytes) {
    if (bytes <= 0) return nullptr;
    void* memory = std::malloc(static_cast<std::size_t>(bytes));
    if (memory == nullptr) return nullptr;
    jobject buffer = env->NewDirectByteBuffer(memory, bytes);
    if (buffer == nullptr) std::free(memory);
    return buffer;
}

extern "C" JNIEXPORT void JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_freeFrameBuffer(JNIEnv* env, jclass, jobject buffer) {
    if (buffer != nullptr) std::free(env->GetDirectBufferAddress(buffer));
}

// ---- Benchmark ------------------------------------------------------------------

// The viewer's frame loop without the screen, as fast as it goes for
// `seconds`: pose the motion (motion_start NaN: no motion), render with the
// gesture controls, copy the pixels out like renderToBuffer. Returns the
// report (format_view_benchmark) with the renderer and `settings` in it.
extern "C" JNIEXPORT jstring JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_benchmarkView(
        JNIEnv* env, jclass, jlong handle, jint width, jint height, jfloat yaw, jfloat pitch, jfloat zoom,
        jint render_flags, jfloat pan_x, jfloat pan_y, jfloat room_yaw, jboolean follow, jfloat dolly,
        jfloat motion_start, jfloat seconds, jstring settings) {
    dmcresource::ViewBenchmarkResult result;
    int out_width = 0, out_height = 0;
    try {
        std::vector<std::uint8_t> pixels;
        const auto controls = view_controls(pan_x, pan_y, room_yaw, follow, dolly);
        float end_frame = 0.0F, loop_start = 0.0F;
        {
            const SessionLock jni_lock{session_mutex()};
            const Session* session = from_handle(handle);
            if (session == nullptr) return new_utf(env, "Nothing to draw.");
            if (std::isfinite(motion_start)) {
                end_frame = dmcresource::motion::motion_end_frame(session);
                loop_start = dmcresource::motion::motion_loop_start_frame(session);
            }
        }
        dmcresource::ViewBenchmarkOptions options;
        options.seconds = std::clamp(static_cast<double>(seconds), 1.0, 120.0);
        dmcresource::frame_profile::reset();
        result = dmcresource::run_view_benchmark(options, [&](int index) {
            // The lock is taken per frame, as the render thread does, so the
            // UI thread is never kept waiting for the whole run.
            const SessionLock jni_lock{session_mutex()};
            Session* session = from_handle(handle);
            if (session == nullptr) return false;
            if (std::isfinite(motion_start)) {
                // One game frame (60 per second) per drawn frame, looping like the viewer.
                float frame = motion_start + static_cast<float>(index);
                if (end_frame > 0.0F && frame > end_frame) {
                    const float span = end_frame - loop_start;
                    frame = span > 0.0F ? loop_start + std::fmod(frame - end_frame, span) : end_frame;
                }
                const dmcresource::frame_profile::Scope timed{dmcresource::frame_profile::Stage::Pose};
                (void)dmcresource::motion::apply_motion_frame(session, frame);
            }
            // The frame the view draws: through the camera when camera mode is on.
            const auto image = dmcresource::spider::camera::render_view_frame(
                session, width, height, dmcresource::benchmark_yaw(yaw, index), pitch, zoom,
                static_cast<std::uint32_t>(render_flags), controls);
            if (image.pixels.empty()) return false;
            out_width = image.width;
            out_height = image.height;
            pixels.resize(image.pixels.size());
            {
                const dmcresource::frame_profile::Scope timed{dmcresource::frame_profile::Stage::CopyOut};
                std::memcpy(pixels.data(), image.pixels.data(), image.pixels.size());
            }
            dmcresource::frame_profile::frame_done();
            return true;
        });
        // Leave the pose where the run started.
        if (std::isfinite(motion_start)) {
            const SessionLock jni_lock{session_mutex()};
            if (Session* session = from_handle(handle)) (void)dmcresource::motion::apply_motion_frame(session, motion_start);
        }
    } catch (...) {
        result.stopped = true;
    }
    try {
        auto text = dmcresource::format_view_benchmark(
            result, dmcresource::view_renderer_description(), out_width, out_height, to_utf8(env, settings));
        // Where the time went, stage by stage (warm-up frames included).
        const auto stages = dmcresource::frame_profile::per_frame_line();
        if (!stages.empty()) text += "\n" + stages;
        return new_utf(env, text.c_str());
    } catch (...) { return new_utf(env, "Benchmark failed."); }
}

// ---- Fly camera ---------------------------------------------------------------

// Fly camera (camera_control.h): the core places the eye where the orbit
// camera stands, flies it, and on the way back leaves the orbit turning round
// the point it looked at. Java forwards fingers and stores the angles it gets.

namespace {
jfloatArray floats(JNIEnv* env, std::initializer_list<float> values) {
    jfloatArray out = env->NewFloatArray(static_cast<jsize>(values.size()));
    if (out != nullptr) env->SetFloatArrayRegion(out, 0, static_cast<jsize>(values.size()), values.begin());
    return out;
}
}  // namespace

extern "C" JNIEXPORT jboolean JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_enterFly(
        JNIEnv*, jclass, jlong handle, jint width, jint height, jfloat yaw, jfloat pitch, jfloat zoom,
        jint render_flags, jfloat pan_x, jfloat pan_y, jfloat room_yaw, jboolean follow, jfloat dolly) {
    try {
        const SessionLock jni_lock{session_mutex()};
        const auto eye = dmcresource::session_camera_eye(from_handle(handle), width, height, yaw, pitch, zoom,
            static_cast<std::uint32_t>(render_flags), view_controls(pan_x, pan_y, room_yaw, follow, dolly));
        if (!eye) return JNI_FALSE;
        dmcresource::camera::enter_fly(*eye);
        return JNI_TRUE;
    } catch (...) { return JNI_FALSE; }
}

// The orbit pose after the flight: {yaw, pitch, pan x, pan y, dolly}.
extern "C" JNIEXPORT jfloatArray JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_leaveFly(JNIEnv* env, jclass, jlong handle, jfloat yaw, jfloat pitch) {
    const SessionLock jni_lock{session_mutex()};
    dmcresource::camera::leave_fly(yaw, pitch, dmcresource::session_camera_distance(from_handle(handle)));
    return floats(env, {yaw, pitch, 0.0F, 0.0F, 0.0F});
}

extern "C" JNIEXPORT void JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_resetCamera(JNIEnv*, jclass) {
    dmcresource::camera::reset();
}

// One frame of flying from the two sticks (finger offsets from their bases in
// pixels, held or not): {yaw, pitch, move boost, move zone}.
extern "C" JNIEXPORT jfloatArray JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_flyTick(
        JNIEnv* env, jclass, jlong handle, jfloat yaw, jfloat pitch, jboolean move_held, jfloat move_dx,
        jfloat move_dy, jboolean look_held, jfloat look_dx, jfloat look_dy, jfloat density, jfloat dt) {
    namespace camera = dmcresource::camera;
    const auto move = move_held == JNI_TRUE ? camera::stick_response(move_dx, move_dy, density)
                                            : camera::StickResponse{};
    const auto look = look_held == JNI_TRUE ? camera::stick_response(look_dx, look_dy, density)
                                            : camera::StickResponse{};
    float speed = 1.0F;
    {
        const SessionLock jni_lock{session_mutex()};
        // Full stick crosses the framed distance in about two seconds.
        speed = std::max(1.0F, dmcresource::session_camera_distance(from_handle(handle)) * 0.5F);
    }
    const auto step = camera::fly_tick(yaw, pitch, move, look, dt, speed);
    return floats(env, {step.yaw, step.pitch, move.boost, static_cast<float>(move.zone)});
}

// A cutscene's camera taken by a gesture (demo_session.h): {yaw, pitch,
// zoom} of the shot it stood at, its eye becoming the free camera's; null
// when the cuts were not driving the view.
extern "C" JNIEXPORT jfloatArray JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_demoTakeCamera(JNIEnv* env, jclass, jlong handle) {
    const SessionLock jni_lock{session_mutex()};
    const auto view = dmcresource::demo::take_camera(from_handle(handle));
    if (!view) return nullptr;
    dmcresource::camera::enter_fly(view->eye);
    return floats(env, {view->yaw, view->pitch, view->zoom});
}

// A stage's start view (spider stage_actions.h): the core reframes the
// session on its spawn point's game camera or its floor; {yaw, pitch, zoom}.
extern "C" JNIEXPORT jfloatArray JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_stageStartView(JNIEnv* env, jclass, jlong handle) {
    const SessionLock jni_lock{session_mutex()};
    const auto view = dmcresource::spider::actions::stage_start_view(from_handle(handle));
    if (!view) return nullptr;
    return floats(env, {(*view)[0], (*view)[1], (*view)[2]});
}

// A cutscene's pad vibration at a frame, 0..255 (core demo::vibration).
extern "C" JNIEXPORT jint JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_demoVibration(JNIEnv*, jclass, jlong handle, jfloat frame) {
    const SessionLock jni_lock{session_mutex()};
    const auto* session = from_handle(handle);
    return session != nullptr ? dmcresource::demo::vibration(*session, frame) : 0;
}

// A cutscene's subtitle at its current frame (core demo::subtitle): its
// lines joined by newlines, null when none shows.
extern "C" JNIEXPORT jstring JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_demoSubtitle(JNIEnv* env, jclass, jlong handle) {
    const SessionLock jni_lock{session_mutex()};
    const auto* session = from_handle(handle);
    const auto shown = session != nullptr ? dmcresource::demo::subtitle(*session) : std::nullopt;
    if (!shown) return nullptr;
    std::string text;
    for (const auto& line : shown->lines) {
        if (!text.empty()) text.push_back('\n');
        text += line;
    }
    return new_utf(env, text.c_str());
}

// How to draw it (messages::layout): {centre x, top, size} as fractions of
// the picture, alpha, front r g b, back r g b (0..255); null when none shows.
extern "C" JNIEXPORT jfloatArray JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_demoSubtitleStyle(JNIEnv* env, jclass, jlong handle) {
    const SessionLock jni_lock{session_mutex()};
    const auto* session = from_handle(handle);
    const auto shown = session != nullptr ? dmcresource::demo::subtitle(*session) : std::nullopt;
    if (!shown) return nullptr;
    const auto l = dmcresource::messages::layout(*shown);
    const auto f = [](std::uint8_t v) { return static_cast<float>(v); };
    return floats(env, {l.centre_x, l.top, l.size, l.alpha, f(l.front[0]), f(l.front[1]), f(l.front[2]),
                        f(l.back[0]), f(l.back[1]), f(l.back[2])});
}

// A cutscene's sound (spider companion_menu.h): the picked .ogg as a
// descriptor; the outcome carries the core's line.
extern "C" JNIEXPORT jobject JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_loadCutsceneSound(JNIEnv* env, jclass, jlong handle, jint fd,
                                                                jstring filename) {
    dmcresource::spider::actions::ActionOutcome outcome;
    try {
        const auto name = to_utf8(env, filename);
        ReadOnlyMap mapped(fd);
        const SessionLock jni_lock{session_mutex()};
        outcome = dmcresource::spider::actions::load_cutscene_sound(
            from_handle(handle), name, fd >= 0 && mapped.valid() ? mapped.data() : nullptr,
            fd >= 0 && mapped.valid() ? mapped.size() : 0U);
    } catch (...) {
    }
    return outcome_object(env, outcome);
}

// The cutscene sound mix the shell streams: {rate, channels}; null without.
extern "C" JNIEXPORT jintArray JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_demoAudioFormat(JNIEnv* env, jclass, jlong handle) {
    const SessionLock jni_lock{session_mutex()};
    const auto format = dmcresource::demo::audio_format(from_handle(handle));
    if (!format) return nullptr;
    return int_array(env, {static_cast<int>(format->sample_rate), static_cast<int>(format->channels)});
}

// The mix's sample frame at a timeline frame.
extern "C" JNIEXPORT jlong JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_demoAudioPosition(JNIEnv*, jclass, jlong handle, jfloat frame) {
    const SessionLock jni_lock{session_mutex()};
    return static_cast<jlong>(dmcresource::demo::audio_position(from_handle(handle), frame));
}

// `frames` sample frames of the mix from `position` (interleaved); null at
// the end.
extern "C" JNIEXPORT jshortArray JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_demoAudioRead(JNIEnv* env, jclass, jlong handle, jlong position,
                                                            jint frames) {
    try {
        std::vector<std::int16_t> samples;
        {
            const SessionLock jni_lock{session_mutex()};
            samples = dmcresource::demo::audio_read(from_handle(handle), static_cast<std::int64_t>(position),
                                                    frames > 0 ? static_cast<std::size_t>(frames) : 0U);
        }
        if (samples.empty()) return nullptr;
        jshortArray out = env->NewShortArray(static_cast<jsize>(samples.size()));
        if (out != nullptr) env->SetShortArrayRegion(out, 0, static_cast<jsize>(samples.size()), samples.data());
        return out;
    } catch (...) { return nullptr; }
}

// The sound of a recorded film (spider/film_sound.h): 48 kHz, stereo.
namespace {
using dmcresource::spider::FilmSound;
FilmSound* film_sound_of(jlong handle) noexcept { return reinterpret_cast<FilmSound*>(static_cast<std::intptr_t>(handle)); }
}  // namespace

extern "C" JNIEXPORT jlong JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_filmSoundNew(JNIEnv*, jclass) {
    try { return static_cast<jlong>(reinterpret_cast<std::intptr_t>(new FilmSound)); } catch (...) { return 0; }
}

extern "C" JNIEXPORT void JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_filmSoundFree(JNIEnv*, jclass, jlong sound) { delete film_sound_of(sound); }

extern "C" JNIEXPORT void JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_filmSoundPlay(JNIEnv* env, jclass, jlong sound, jshortArray samples, jint rate) {
    try {
        if (sound == 0 || samples == nullptr || rate <= 0) return;
        std::vector<std::int16_t> pcm(static_cast<std::size_t>(env->GetArrayLength(samples)));
        env->GetShortArrayRegion(samples, 0, static_cast<jsize>(pcm.size()), pcm.data());
        film_sound_of(sound)->play(pcm, static_cast<std::uint32_t>(rate));
    } catch (...) {}
}

extern "C" JNIEXPORT void JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_filmSoundStop(JNIEnv*, jclass, jlong sound) {
    if (sound != 0) film_sound_of(sound)->stop();
}

// The film's next `frames` sample frames, interleaved.
extern "C" JNIEXPORT jshortArray JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_filmSoundRead(JNIEnv* env, jclass, jlong sound, jlong handle, jfloat frame,
                                                            jboolean playing, jint frames) {
    try {
        if (sound == 0 || frames <= 0) return nullptr;
        std::vector<std::int16_t> pcm(static_cast<std::size_t>(frames) * FilmSound::channels);
        {
            const SessionLock jni_lock{session_mutex()};
            film_sound_of(sound)->read(handle != 0 ? from_handle(handle) : nullptr, frame, playing == JNI_TRUE, pcm);
        }
        jshortArray out = env->NewShortArray(static_cast<jsize>(pcm.size()));
        if (out != nullptr) env->SetShortArrayRegion(out, 0, static_cast<jsize>(pcm.size()), pcm.data());
        return out;
    } catch (...) { return nullptr; }
}

// The five base rooms (spider/base_rooms.h). The shell calls these from one
// worker; what it shows it reads there too.
namespace {
using dmcresource::spider::BaseRooms;
using dmcresource::spider::RoomPart;
BaseRooms* rooms_of(jlong handle) noexcept { return reinterpret_cast<BaseRooms*>(static_cast<std::intptr_t>(handle)); }
bool is_room_part(jint part) noexcept { return part >= 0 && part < static_cast<jint>(RoomPart::count); }
void push_steps(std::vector<std::string>& out, const std::vector<BaseRooms::Step>& steps) {
    for (const auto& step : steps) out.insert(out.end(), {std::to_string(static_cast<int>(step.part)), step.file, step.handle});
}
}  // namespace

extern "C" JNIEXPORT jlong JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_baseRoomsNew(JNIEnv* env, jclass, jstring text) {
    try {
        auto rooms = std::make_unique<BaseRooms>();
        rooms->restore(to_utf8(env, text));
        return static_cast<jlong>(reinterpret_cast<std::intptr_t>(rooms.release()));
    } catch (...) { return 0; }
}

extern "C" JNIEXPORT void JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_baseRoomsFree(JNIEnv*, jclass, jlong rooms) { delete rooms_of(rooms); }

// What the shell shows: the text to store, the chosen number, its spawn point,
// the rooms' handles 1..5, the archives loaded now (room, effects, config, sounds).
extern "C" JNIEXPORT jobjectArray JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_baseRoomsState(JNIEnv* env, jclass, jlong rooms) {
    try {
        if (rooms == 0) return nullptr;
        const BaseRooms& all = *rooms_of(rooms);
        std::vector<std::string> out{all.text(), std::to_string(all.chosen()), std::to_string(all.spawn())};
        for (int number = 1; number <= BaseRooms::count; ++number) out.push_back(all.room(number));
        for (jint part = 0; is_room_part(part); ++part) out.push_back(dmcresource::spider::loaded_room_part(static_cast<RoomPart>(part)));
        return utf_array(env, out);
    } catch (...) { return nullptr; }
}

extern "C" JNIEXPORT void JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_baseRoomsChoose(JNIEnv*, jclass, jlong rooms, jint number) {
    if (rooms != 0) (void)rooms_of(rooms)->choose(number);
}

// Clears what is drawn; {part, "", handle} for each archive the number keeps.
extern "C" JNIEXPORT jobjectArray JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_baseRoomsStart(JNIEnv* env, jclass, jlong rooms) {
    try {
        std::vector<std::string> out;
        if (rooms != 0) {
            const SessionLock jni_lock{session_mutex()};
            push_steps(out, rooms_of(rooms)->start());
        }
        return utf_array(env, out);
    } catch (...) { return nullptr; }
}

// {"1" = loaded, message, then part, file, handle of each archive that comes with it}.
extern "C" JNIEXPORT jobjectArray JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_baseRoomsLoad(JNIEnv* env, jclass, jlong rooms, jlong library, jint part, jstring name,
                                                            jstring handle, jstring folder, jint fd, jboolean keep) {
    try {
        if (rooms == 0 || !is_room_part(part) || fd < 0) return nullptr;
        const ReadOnlyMap mapped(fd);
        const std::string file = to_utf8(env, name), kept = to_utf8(env, handle), near = to_utf8(env, folder);
        const auto load = [&] {
            return rooms_of(rooms)->load(static_cast<RoomPart>(part), file, kept, near, mapped.valid() ? mapped.data() : nullptr,
                                         mapped.valid() ? mapped.size() : 0U, keep == JNI_TRUE,
                                         library != 0 ? reinterpret_cast<dmcresource::spider::GameLibrary*>(static_cast<std::intptr_t>(library)) : nullptr);
        };
        BaseRooms::Loaded done;
        if (static_cast<RoomPart>(part) == RoomPart::config) {
            const SessionLock jni_lock{session_mutex()};
            done = load();
        } else {
            done = load();  // a big room takes a while: the view goes on
        }
        std::vector<std::string> out{done.ok ? "1" : "0", done.message};
        push_steps(out, done.next);
        return utf_array(env, out);
    } catch (...) { return nullptr; }
}

// Part -1: the room and all of its archives.
extern "C" JNIEXPORT void JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_baseRoomsRemove(JNIEnv*, jclass, jlong rooms, jint part) {
    if (rooms == 0) return;
    const SessionLock jni_lock{session_mutex()};
    if (part < 0) rooms_of(rooms)->clear();
    else if (is_room_part(part)) rooms_of(rooms)->remove(static_cast<RoomPart>(part));
}

extern "C" JNIEXPORT void JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_baseRoomsSetSpawn(JNIEnv*, jclass, jlong rooms, jint index) {
    if (rooms != 0) rooms_of(rooms)->set_spawn(index);
}

extern "C" JNIEXPORT void JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_baseRoomsStand(JNIEnv*, jclass, jlong rooms) {
    if (rooms == 0) return;
    const SessionLock jni_lock{session_mutex()};
    rooms_of(rooms)->stand();
}

// Where the HUD draws a stick's knob for a finger offset (px): {dx, dy}.
extern "C" JNIEXPORT jfloatArray JNICALL
Java_com_dmcrengine_nativeviewer_NativeBridge_stickKnob(JNIEnv* env, jclass, jfloat dx, jfloat dy, jfloat density) {
    const auto knob = dmcresource::camera::stick_knob(dx, dy, density);
    return floats(env, {knob.first, knob.second});
}

