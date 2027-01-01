/*
 * DMC Native Reader: the C API over the core, for shells that are not
 * Android (the Swift shells for macOS and iOS import it through
 * module.modulemap). It mirrors what the Android shell asks the core over
 * JNI: every decision and every line of text is the core's; a shell reads
 * files, draws what it is given and stores the user's choices.
 *
 * Strings returned as `char*` are the caller's and go back through
 * dmc_string_free. Lists (settings, the motion strip) are owned by their
 * handle and stay valid until it is freed.
 *
 * Threads: every call that takes a session holds the core's session lock
 * for its whole use (the JNI shell takes the same lock), so a frame drawn on
 * a render thread and a change made on the UI thread never overlap. A call
 * waits while a frame is being drawn. The stage room and the camera are the
 * core's own state, not a session's, and have their own locks. Opening a
 * file (dmc_open, dmc_open_source) takes no session lock: it reads only the
 * bytes and makes a new session, so a large archive opens while other
 * sessions keep drawing.
 *
 * Ownership: a session from dmc_open, dmc_open_description, dmc_open_source, dmc_open_child,
 * dmc_assemble, dmc_compose or dmc_open_uv_gallery is the caller's and is
 * closed once with dmc_close. A session built from others (a child, an
 * assembly, a composition) owns copies of what it needs: its sources may be
 * closed before it.
 */
#ifndef DMC_READER_H
#define DMC_READER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct dmc_session dmc_session;

void dmc_string_free(char* text);

/* ---- Opening ----------------------------------------------------------- */

typedef enum dmc_opened_as {
    DMC_OPENED_REJECTED = 0,     /* no module accepted the file; title says why */
    DMC_OPENED_PLAIN = 1,
    DMC_OPENED_ASSEMBLED_PAC = 2,
    DMC_OPENED_STAGE = 3
} dmc_opened_as;

typedef struct dmc_open_result {
    dmc_session* session;        /* NULL when rejected */
    dmc_opened_as opened_as;
    char* title;                 /* free with dmc_string_free */
    bool room_effects;           /* a stage effect bank: also the room's effects */
} dmc_open_result;

/* How a picked file opens, decided by the core (spider open_resource). */
dmc_open_result dmc_open(const char* name, const uint8_t* bytes, size_t size);
/* The file as its description, with no format module run: for a file the
 * reader closed on the last time it opened it (the JNI describe_only open). */
dmc_open_result dmc_open_description(const char* name, const uint8_t* bytes, size_t size);
void dmc_close(dmc_session* session);

size_t dmc_child_count(const dmc_session* session);
char* dmc_child_title(const dmc_session* session, size_t index);
dmc_session* dmc_open_child(const dmc_session* session, size_t index);

/* Typed child-slot metadata (API v3), without running a decoder or parsing
 * dmc_info_text. The return value is only a successful slot lookup: it does
 * not mean the payload decoded. `bounds_valid` reports a validated source
 * mapping separately from `status`, which reports a recognized format. */
typedef uint32_t dmc_slot_status;  /* fixed width: values are uint32_t */
enum {
    DMC_SLOT_VALID    = 0u,  /* archive reader assigned a typed format */
    DMC_SLOT_OPAQUE   = 1u,  /* family label only, no module format */
    DMC_SLOT_EMPTY    = 2u,  /* known child with neither payload bytes nor a span */
    DMC_SLOT_MALFORMED= 3u   /* reserved: canonical parser excludes such slots */
};

typedef struct dmc_slot_meta {
    char*           family;        /* caller-owned COPY: dmc_string_free; "" when none ("UNKNOWN" normalised) */
    dmc_slot_status status;        /* slot classification, not decode success */
    uint64_t        offset;        /* from the start of the parent's source span */
    uint64_t        length;        /* exact slot byte length, never a preview size */
    uint8_t         bounds_valid;  /* 1 only for a validated, overflow-safe span */
} dmc_slot_meta;

/* Lookup slot `index` of `parent`. On any failure returns false and zeroes
 * *out. On success, `family` is a caller-owned string (dmc_string_free) that
 * stays valid after dmc_close(parent); the numbers are a snapshot and carry
 * no pointer into the session. `status` classifies the slot payload/format
 * independently of geometry: a child with payload bytes or a span is VALID
 * (typed format) or OPAQUE (no module format) even without a parent-relative
 * mapping; only a child with neither is EMPTY. Derived UV slots are OPAQUE
 * with an empty family. When no validated mapping exists, offset and length
 * are 0 and bounds_valid is 0 for every status. Never returns raw slot bytes.
 * The span is in the bytes the Reader parsed: for an archive stored with
 * zlib-compressed slots (or uncompressed PTX textures it shows as BC3) that is
 * the archive it rebuilt, not the file; decode such a child with
 * dmc_child_texture / dmc_child_effect_bank instead of slicing the file. */
bool dmc_child_meta(const dmc_session* parent, size_t index, dmc_slot_meta* out);

/* A file opened as a source for dmc_assemble or dmc_compose: the file
 * itself, without open_resource's decisions (no stage fallback, no PAC
 * assembly). NULL when no module accepts it. */
dmc_session* dmc_open_source(const char* name, const uint8_t* bytes, size_t size);

/* ---- Lists of strings ---------------------------------------------------- */

typedef struct dmc_strings dmc_strings;

size_t dmc_strings_count(const dmc_strings* list);
const char* dmc_strings_at(const dmc_strings* list, size_t index);  /* NULL past the end */
void dmc_strings_free(dmc_strings* list);

/* ---- Assembling and composing (spider session actions) ------------------ */

/* A character's PACs as one scene (pac_assembly): `archives` are sources,
 * `names` their file names; `enemy_variant` picks the class of an archive
 * shared by several (dmc_variant_names lists them). NULL when nothing could
 * be assembled. */
dmc_session* dmc_assemble(const dmc_session* const* archives, const char* const* names, size_t count,
                          size_t enemy_variant);

/* The classes an archive holds, by its file name (em000.pac: CEm000...);
 * empty for an archive of one class. */
dmc_strings* dmc_variant_names(const char* archive_name);
/* The archives a character loads with it (the shell adds them from the same
 * folder): one "kind\tfile\tlabel\tstart" line each; kind weapon, motions
 * or dt (a devil-trigger body that replaces the body), start 1 when it is
 * added as the character opens. Empty for other archives. */
dmc_strings* dmc_character_kit(const char* archive_name);

/* MODs as one composite model; part 0 is the host the others attach to.
 * At least two parts. */
dmc_session* dmc_compose(const dmc_session* const* parts, const char* const* names, size_t count);
/* The open model `base` (a MOD, or parts put together already) with `count`
 * more MODs as further parts, as a new session: the base's parts keep their
 * textures and places, and none of its files is read again. The new parts have
 * no textures until some are attached. `title` (may be NULL): the parts' names,
 * to be freed with dmc_string_free. NULL: a part is no MOD, or the base is an
 * assembled archive. */
dmc_session* dmc_add_models(const dmc_session* base, const char* base_name, const dmc_session* const* more,
                            const char* const* names, size_t count, char** title);

/* A PTX's textures onto the model (part < 0) or onto one composite part.
 * On false, dmc_info_text tells why. */
bool dmc_attach_ptx(dmc_session* session, int part, const char* name, const uint8_t* bytes, size_t size);

/* ---- Composite parts ----------------------------------------------------- */

typedef struct dmc_part {
    const char* name;
    const char* state;               /* the core's one-line description */
    size_t node_count;
    const char* const* node_names;
    int default_attachment;          /* the joint it hangs from by default; -1 none */
} dmc_part;

typedef struct dmc_parts dmc_parts;

/* The composite's parts now (a snapshot: build it again after a change). */
dmc_parts* dmc_parts_list(const dmc_session* session);
size_t dmc_parts_count(const dmc_parts* parts);
const dmc_part* dmc_parts_at(const dmc_parts* parts, size_t index);
void dmc_parts_free(dmc_parts* parts);

/* Hangs part `child` from joint `joint` of part `host`, or puts it back in
 * its source coordinates. Returns the core's status name ("applied",
 * "reset", or why not), freed with dmc_string_free. */
char* dmc_part_attach(dmc_session* session, size_t host, size_t child, uint32_t joint);
char* dmc_part_reset(dmc_session* session, size_t child);

/* ---- Children's pictures, UV maps, the Info picture --------------------- */

/* Child `index`'s thumbnail: its size (0 x 0 when it has none), then RGBA8. */
bool dmc_child_preview_size(const dmc_session* session, size_t index, int* width, int* height);
bool dmc_child_preview(const dmc_session* session, size_t index, uint8_t* rgba, size_t capacity);

/* The model's UV maps as a session of their own (one child per map). */
dmc_session* dmc_open_uv_gallery(const dmc_session* session);

/* A session with two pictures (a model's texture and its Info picture)
 * shows the Info one while it is set; dmc_image_preview follows. */
bool dmc_has_dual_preview(const dmc_session* session);
bool dmc_info_preview_active(const dmc_session* session);
bool dmc_set_info_preview(dmc_session* session, bool info);

/* The file a session was built from, when it is one the user may save (an
 * assembled or re-encoded file): its name and bytes, borrowed until the
 * session changes or closes. False when there is nothing to save. */
bool dmc_source(const dmc_session* session, const char** name, const uint8_t** bytes, size_t* size);

/* Black Widow state bits (spider/black_widow.h): what the session can do. */
uint64_t dmc_state_flags(const dmc_session* session);

/* ---- Text ---------------------------------------------------------------- */

char* dmc_welcome_text(const char* app_version, const char* native_build);

typedef struct dmc_staged_file {
    const char* role;
    const char* name;
} dmc_staged_file;

/* The open session's Info (spider session_info_text). */
char* dmc_info_text(const dmc_session* session, const char* title, size_t navigation_depth,
                    const char* back_title, const dmc_staged_file* staged, size_t staged_count);

/* File health: returns 0 fine, 1 notice (orange), 2 problem (red); *report
 * (when given) receives the text for the Info window. */
int dmc_file_health(const dmc_session* session, const char* filename, char** report);
/* The file check (preflight.h): the opened bytes and their
 * companions by SHA-256, the route of every slot, and three verdicts kept
 * apart: structure, engine, original game. As text, or as JSON of the schema
 * "dmc.preflight/1". */
char* dmc_preflight(dmc_session* session, bool as_json);
/* The open file against another one, such as a file of the game and a changed
 * copy of it: which files inside differ and in what. Text. */
char* dmc_compare(const dmc_session* session, const char* name, const uint8_t* bytes, size_t size);
/* The bytes of the open file and what each of them is (file_map.h). A page:
 * title, about, `rows` rows of `per_row` bytes from `at`, size, at, the places
 * of the pages before and after, its part, the part above (-1: none); then
 * title, detail, place and part of every part in it. `part` -1: the one at
 * `at`; -2 - n: part n, from its start. No strings when the file's bytes are not at hand. */
dmc_strings* dmc_bytes_page(const dmc_session* session, uint64_t at, int part, int rows, int per_row);
/* Looks for a place ("0x1A0", "@416"), bytes ("4D 4F 44"), a number ("1.5f",
 * "300i", "300w") or text, from `from` and then from the start: what was found
 * in words, and its place ("": nowhere). */
dmc_strings* dmc_bytes_find(const dmc_session* session, const char* wanted, uint64_t from);
/* The whole map as text, a part a line. */
char* dmc_file_map(const dmc_session* session);
/* For programs that want numbers (session_tables.h). The joints of the pose at
 * `motion_frame` (NaN: as it stands), a line each: the ones whose name or
 * number has one of `words`, at most `most`. NULL: there are none. */
char* dmc_joints_text(dmc_session* session, float motion_frame, const char* words, size_t most);
/* What happens along a motion of the archive's library, by frames. */
char* dmc_motion_events(const dmc_session* session, size_t library_index);
/* The files it belongs with in its archive; empty: none are known. */
char* dmc_related_files(const dmc_session* session);
/* What the opened file is, in one line of plain words, to show as it opens;
 * dmc_info_text begins with the longer form (spider/about.h). */
char* dmc_about_line(const dmc_session* session, const char* name);

/* ---- The view ------------------------------------------------------------ */

typedef struct dmc_view {
    float yaw;
    float pitch;
    float zoom;
    uint32_t render_flags;       /* dmc_apply_settings' flags plus the view's own bits */
    float pan_x;
    float pan_y;
    float room_yaw;
    bool follow;
    float dolly;
    float motion_frame;          /* NaN: leave the pose as it is */
    void* window;                /* NULL: pixels back; else the view's window the frame may go straight
                                    to (macOS / iOS: its CAMetalLayer*, held until dmc_gpu_release) */
} dmc_view;

/* A texture's own picture (a DDS, a PTX's chosen texture): its size, 0 x 0
 * when the session shows none; then its RGBA8 rows into `rgba`. A session
 * with a picture is shown as it, not through dmc_render. */
bool dmc_image_preview_size(const dmc_session* session, int* width, int* height);
bool dmc_image_preview(const dmc_session* session, uint8_t* rgba, size_t capacity);

/* ---- Fingers on the view (spider/touch.h) ---------------------------------
 * One recogniser for every touch screen: the shell hands over its fingers and
 * the time, the core moves `view` and says what is left for the shell to do.
 * One thread uses a recogniser at a time. */
typedef struct dmc_touch dmc_touch;
typedef struct dmc_finger {
    int64_t id;
    float x, y; /* view pixels */
} dmc_finger;
typedef struct dmc_touch_surface {
    int width, height;
    float density;    /* pixels per point (dp) */
    float per_mm;     /* pixels per millimetre of the glass */
    uint32_t allowed; /* DMC_TOUCH_ALL, or without what the user switched off */
    bool room_shown;  /* a twist turns the model in its room */
    bool flat;        /* the UV layout: nothing to move */
} dmc_touch_surface;
#define DMC_TOUCH_ALL 0x7FFFu
/* The gestures the user may switch off: an item's id is its bit of `allowed`;
 * the message says what is always on. */
struct dmc_menu* dmc_gesture_menu(void);
enum { DMC_TOUCH_DOWN = 0, DMC_TOUCH_MOVE = 1, DMC_TOUCH_UP = 2, DMC_TOUCH_CANCEL = 3 };
enum {
    DMC_ACT_MOVED = 1,          /* the view changed: draw it */
    DMC_ACT_TAP = 2,            /* at x, y; value 1: in camera mode */
    DMC_ACT_DOUBLE_TAP = 3,     /* the same */
    DMC_ACT_HOLD = 4,           /* the same; the shell may answer with dmc_touch_scrub */
    DMC_ACT_SCRUB = 5,          /* by `value` motion frames */
    DMC_ACT_SCRUB_END = 6,
    DMC_ACT_STEP_MOTION = 7,    /* value -1 / 1 */
    DMC_ACT_STEP_VARIANT = 8,   /* value -1 / 1 */
    DMC_ACT_TOGGLE_BARS = 9,
    DMC_ACT_TAKE_PICTURE = 10,
    DMC_ACT_STEP_EXPOSURE = 11, /* value -1 / 1 */
    DMC_ACT_LEVEL = 12,         /* level the camera */
    DMC_ACT_SAY = 13,           /* show the line */
    DMC_ACT_CAMERA_TAKEN = 14,  /* a cutscene's camera is the finger's now */
    DMC_ACT_SHOW_ZOOM = 15,     /* a read-out at x, y; the line says it */
    DMC_ACT_SHOW_DOLLY = 16,    /* held finger x, y; moving one x2, y2 */
    DMC_ACT_SHOW_TURN = 17,     /* held finger x, y; value degrees */
    DMC_ACT_FADE_READOUT = 18,
    DMC_ACT_DROP_READOUT = 19,
    DMC_ACT_FOLLOW = 20         /* view.follow changed; the line says it */
};
typedef struct dmc_touch_event {
    int act;
    float x, y, x2, y2, value, value2;
    const char* line; /* until the next call with the same recogniser */
} dmc_touch_event;
dmc_touch* dmc_touch_new(void);
void dmc_touch_free(dmc_touch* touch);
/* `fingers`: every finger on the view, the one going up too; `changed`: the
 * one that came down or goes up. `seconds`: any clock that runs on. The
 * number of events, read with dmc_touch_event_at. */
size_t dmc_touch_send(dmc_touch* touch, dmc_session* session, int phase, int64_t changed, const dmc_finger* fingers,
                      size_t finger_count, double seconds, const dmc_touch_surface* surface, dmc_view* view);
/* Time passing, with every drawn frame while dmc_touch_busy: a long press, a
 * lone tap, the turn after a flick. */
size_t dmc_touch_tick(dmc_touch* touch, double seconds, const dmc_touch_surface* surface, dmc_view* view);
dmc_touch_event dmc_touch_event_at(const dmc_touch* touch, size_t index);
bool dmc_touch_busy(const dmc_touch* touch);
/* Fingers are down, or the view still turns. */
bool dmc_touch_moving(const dmc_touch* touch);
/* The held finger steps through the motion from now on. */
void dmc_touch_scrub(dmc_touch* touch);
/* Forgets everything: another file, a reset view, flying. */
void dmc_touch_clear(dmc_touch* touch);

/* Draws a frame into `rgba` (width * height * 4 bytes, rows top down).
 * Each side is DMC_RENDER_MIN_SIDE..DMC_RENDER_MAX_SIDE pixels; a shell
 * scales a smaller view up from the smallest frame.
 * Returns 0 on failure, 1 drawn, 2 drawn but the motion could not be posed. */
#define DMC_RENDER_MIN_SIDE 64
#define DMC_RENDER_MAX_SIDE 8192
int dmc_render(dmc_session* session, int width, int height, const dmc_view* view, uint8_t* rgba,
               size_t capacity);

/* Bit 4 of dmc_render's result: the frame went straight to the view's window
 * (dmc_view.window); nothing was copied into `rgba`. Whether a frame goes there
 * is the core's call (Graphics → Show frames, the photo camera). */
#define DMC_RENDER_SHOWN 4

/* The view's window is going away: the core lets go of it if it holds it. */
void dmc_gpu_release(void* window);

/* ---- Group 2: picking, holding, camera, fly, export, capture ------------- *
 * Every decision is the core's; a shell sends the touch, the stick or the
 * sensor reading and shows what comes back. Calls without a session work on
 * the core's camera state (camera_control), which has its own lock. */

/* What lies under point (x, y) of a width x height view. */
typedef enum dmc_pick_kind {
    DMC_PICK_NONE = 0,
    DMC_PICK_MODEL = 1,
    DMC_PICK_ROOM = 2,
    DMC_PICK_PLACED = 3          /* `place` was set and the room's actor now stands there */
} dmc_pick_kind;

typedef struct dmc_pick_result {
    int kind;                    /* dmc_pick_kind */
    int joint;                   /* the model's joint under the point, -1 none */
    char* joint_name;            /* "" when none */
    int marker;                  /* a stage configuration marker held, -1 none */
    char* marker_title;
    float room_point[3];         /* where the ray met the room (kind ROOM / PLACED) */
} dmc_pick_result;

/* With `place`, a point on the room's floor (and no model in front) moves the
 * room's actor there. Free the strings with dmc_pick_result_free. */
dmc_pick_result dmc_pick(dmc_session* session, int width, int height, const dmc_view* view, float x, float y,
                         bool place);
void dmc_pick_result_free(dmc_pick_result* result);

/* What the core tells a shell after an action: show `message`, then take one
 * platform step. Free the strings with dmc_outcome_free. */
typedef enum dmc_shell_step {
    DMC_STEP_NONE = 0,
    DMC_STEP_PICK_STAGE_CONFIG = 1,
    DMC_STEP_SHOW_MARKER_CARD = 2,
    DMC_STEP_START_SCRUB = 3,
    DMC_STEP_OPEN_SESSION = 4,
    DMC_STEP_LEAVE_FLY = 5,
    DMC_STEP_PICK_CUTSCENE_SOUND = 6,
    DMC_STEP_RESET_VIEW = 7
} dmc_shell_step;

typedef struct dmc_outcome {
    bool ok;
    int step;                    /* dmc_shell_step */
    char* message;               /* the core's text; "" when there is nothing to say */
    int marker;                  /* SHOW_MARKER_CARD: which marker, else -1 */
    char* title;                 /* OPEN_SESSION: the opened session's title */
} dmc_outcome;

void dmc_outcome_free(dmc_outcome* outcome);

/* The view's long press at (x, y): a joint's card, a marker's card, or a
 * scrub of the motion under the finger (`joints`, `scrub`: what the shell's
 * view offers right now). */
dmc_outcome dmc_hold(const dmc_session* session, int width, int height, const dmc_view* view, float x, float y,
                     bool joints, bool scrub);

/* The framed distance and how far the camera may dolly, model units. */
bool dmc_camera_metrics(const dmc_session* session, float* distance, float* dolly_limit);

/* Camera mode: the viewfinder is on (the photo camera's view). */
bool dmc_camera_mode(void);

/* Touch gestures (camera_control). A gesture is claimed when it starts; only
 * the claimed one moves the camera until dmc_end_touch. */
typedef enum dmc_gesture {
    DMC_GESTURE_NONE = 0,
    DMC_GESTURE_ZOOM = 1,
    DMC_GESTURE_DOLLY = 2,
    DMC_GESTURE_TURN = 3
} dmc_gesture;

bool dmc_claim_gesture(int gesture);
void dmc_end_touch(void);
void dmc_camera_reset(void);
/* A pinch's zoom `next` after `touch_zoom`; `settling` while the fingers lift.
 * False when the core keeps the zoom where it is. */
bool dmc_zoom_step(float touch_zoom, float next, bool settling);
/* Levels the camera (no roll); turns the roll by `radians` and returns the roll now. */
void dmc_camera_level(void);
float dmc_camera_roll(float radians);
/* The camera keeps the screen's orientation (the shell then locks rotation). */
bool dmc_camera_holds_orientation(void);

/* The gyroscope: the shell reads the sensor, the core turns the camera. */
bool dmc_gyro_active(void);
void dmc_gyro_reset(void);
/* The device's attitude now; out[0], out[1]: the yaw and pitch to show. */
void dmc_gyro_turn(float heading, float elevation, float roll, float out[2]);

/* Fly mode: the eye moves with two on-screen sticks. */
bool dmc_fly_enter(const dmc_session* session, int width, int height, const dmc_view* view);

typedef struct dmc_fly_step {
    float yaw;
    float pitch;
    float boost;                 /* the move stick's speed factor (outer ring) */
    int zone;                    /* 0 inside the dead band, then 1.. per zone reached */
} dmc_fly_step;

/* One tick of `dt` seconds: each stick held or not, its finger offset in
 * pixels from the stick's base on a screen of `density`. */
dmc_fly_step dmc_fly_tick(const dmc_session* session, float yaw, float pitch, bool move_held, float move_dx,
                          float move_dy, bool look_held, float look_dx, float look_dy, float density, float dt);
void dmc_fly_leave(const dmc_session* session, float yaw, float pitch);
/* Where the stick's knob is drawn for a finger offset; out[0], out[1] in pixels. */
void dmc_stick_knob(float dx, float dy, float density, float out[2]);
/* Walks the fly eye (model units) along the ground; false when not flying. */
bool dmc_walk(float yaw, float forward, float right, float up);
bool dmc_walk_active(void);

/* The viewfinder over a width x height view: frame and guide lines in view
 * pixels, and the status line. Free with dmc_finder_free. */
typedef struct dmc_finder {
    bool shown;
    float frame[4];              /* x, y, width, height */
    size_t line_count;
    float* lines;                /* 4 floats per line: x0, y0, x1, y1 */
    char* status;
} dmc_finder;

dmc_finder dmc_viewfinder(const dmc_session* session, int width, int height, float zoom, bool recording,
                          int recorded_seconds);
void dmc_finder_free(dmc_finder* finder);

/* An RGBA8 picture made by the core (rows top down). Free with dmc_image_free. */
typedef struct dmc_image {
    int width;
    int height;
    uint8_t* rgba;               /* width * height * 4 bytes */
} dmc_image;

void dmc_image_free(dmc_image* image);

/* PNG export of the view: its size, then the picture (NULL when the session
 * has nothing to export). The shell encodes and saves it. */
bool dmc_export_image_size(const dmc_session* session, int* width, int* height);
dmc_image* dmc_render_export(const dmc_session* session);

/* The photo camera's picture (`video` false) or video frame (true), full
 * size, for a view of view_width x view_height. view->motion_frame and
 * `motion_fps` say how the scene moves while the shutter is open. */
dmc_image* dmc_render_capture(dmc_session* session, bool video, int view_width, int view_height,
                              const dmc_view* view, float motion_fps);

/* Draws the view for `seconds` (1..120) and returns the core's report; with a
 * finite `motion_start` the motion plays from there, one game frame per drawn
 * frame. `settings` is the shell's line of active settings for the report. */
char* dmc_benchmark(dmc_session* session, int width, int height, const dmc_view* view, float motion_start,
                    float seconds, const char* settings);

/* ---- The view's touch math (#45): every shell moves the camera alike ---- *
 * A shell reports what the fingers or the pointer did; the core changes the
 * view's yaw, pitch, zoom, pan and room yaw. No session, no lock. Functions
 * returning bool say whether the view changed (draw a new frame then). */

/* A model's start view: a front three-quarter view, zoom 1, no pan. Leaves
 * render_flags, follow, dolly and motion_frame as they are. */
void dmc_view_reset(dmc_view* view);
/* One finger or the pointer moved by dx, dy pixels: grab-and-turn. */
bool dmc_view_drag(dmc_view* view, float dx, float dy);
/* Two fingers moved together over a width x height view: the content follows. */
bool dmc_view_pan(dmc_view* view, float dx, float dy, int width, int height);
/* The camera itself moved towards its subject by `amount` (> 0) or back: the
 * new dolly, slower the closer it is, up to dmc_camera_metrics' limit. */
float dmc_dolly_step(float dolly, float amount, float limit);
/* The signed turn between two finger angles (radians), the short way round. */
float dmc_angle_delta(float from, float to);
/* Two fingers turned: with the room drawn the model turns in it, else the view. */
bool dmc_view_twist(dmc_view* view, float radians, bool room_shown);
/* A flat picture (a font, a texture, a page): all zero shows it whole. It is
 * enlarged about a point, moved, and never leaves the view. Everything in the
 * view's pixels from its top left; `size`: view width and height, picture
 * width and height. Each step says whether anything changed. */
typedef struct dmc_picture_view {
    float zoom, pan_x, pan_y;
    int32_t fingers; /* the touch under way */
    float mid_x, mid_y, span, strayed;
    double down_at, tap_at;
    float tap_x, tap_y;
} dmc_picture_view;
/* Where it is drawn: x, y, width, height. */
void dmc_picture_place(const dmc_picture_view* state, const float size[4], float rect[4]);
bool dmc_picture_zoom(dmc_picture_view* state, float factor, float x, float y, const float size[4]);
bool dmc_picture_move(dmc_picture_view* state, float dx, float dy, const float size[4]);
/* A double click: filling the view about that point, or whole again. */
bool dmc_picture_toggle(dmc_picture_view* state, float x, float y, const float size[4]);
/* Fingers: one moves, two enlarge, two taps toggle (as dmc_touch_send). */
bool dmc_picture_touch(dmc_picture_view* state, int phase, int64_t changed, const dmc_finger* fingers, size_t finger_count,
                       double seconds, float density, const float size[4]);
/* A pinch by `scale` since the touch began at `touch_zoom`: the new zoom,
 * within DMC_ZOOM_MIN..DMC_ZOOM_MAX. */
#define DMC_ZOOM_MIN 0.15f
#define DMC_ZOOM_MAX 8.0f
float dmc_pinch_zoom(float touch_zoom, float scale);

/* Inertia after a flick: velocity in pixels per second, density in pixels
 * per dp (1 for a desktop pointer). */
typedef struct dmc_spin {
    float yaw_rate;
    float pitch_rate;
} dmc_spin;

/* True when the flick was fast enough to spin the view. */
bool dmc_fling(float velocity_x, float velocity_y, float density, dmc_spin* spin);
/* Advances the spin by dt seconds; false once it has stopped. */
bool dmc_spin_step(dmc_view* view, dmc_spin* spin, float dt);

/* ---- Group 3: animations (motion_player) --------------------------------- *
 * Each load returns the core's one-line report (dmc_string_free). */

/* A motion file the user picked (MOT, a motion PAC) onto the model. */
char* dmc_load_motion(dmc_session* session, const char* name, const uint8_t* bytes, size_t size);
/* Motion `index` of the session's own library (dmc_motion_strip: library_index). */
char* dmc_load_library_motion(dmc_session* session, size_t index);
/* Motion `motion` driven by MotionScript `script` (dmc_motion_strip: the card's scripts). */
char* dmc_load_scripted_motion(dmc_session* session, size_t script, size_t motion);
/* Whether script `script` can play library motion `motion`. */
bool dmc_motion_script_can_play(const dmc_session* session, size_t script, size_t motion);
/* The slot script `script` drives, -1 none. */
int dmc_motion_script_slot(const dmc_session* session, size_t script);
/* The loaded motion's last frame and the frame its loop goes back to (60 per
 * second); false when no motion is loaded. */
bool dmc_motion_range(const dmc_session* session, float* end_frame, float* loop_start);
/* The clock of the playing motion (spider/playback.h): how it loops, where it
 * ends and when a cutscene's sound starts again are decided in the core. The
 * shell owns the clock and says how much time has passed; these are cheap and
 * take no lock, so a drawing loop can call them. */
typedef struct dmc_playback {
    float end, loop_start; /* frames, 60 a second; end 0: it runs on */
    float frame;           /* where it stands; not a number: no motion */
    bool playing;
    bool sound;            /* it has a sound of its own (a cutscene) */
} dmc_playback;
/* The clock of the motion the session has now, at its first frame, standing. */
dmc_playback dmc_playback_bind(const dmc_session* session);
/* Plays on; one that stood at its end plays from the start. False: no motion. */
bool dmc_playback_start(dmc_playback* clock);
void dmc_playback_stop(dmc_playback* clock);
void dmc_playback_seek(dmc_playback* clock, float frame);
enum { DMC_PLAYBACK_SOUND_AGAIN = 1, DMC_PLAYBACK_ENDED = 2 };
/* Moves it on; DMC_PLAYBACK_* bits: start the sound again from its frame; it
 * played once and stands stopped on its last frame. `stretches_sound`: the
 * shell can play a cutscene's sound at another speed. */
int dmc_playback_advance(dmc_playback* clock, float seconds, float speed, bool stretches_sound);

/* An enemy class's own events (effects it fires), by name; firing one by index. */
dmc_strings* dmc_class_events(const dmc_session* session);
bool dmc_trigger_class_event(dmc_session* session, size_t index);

/* ---- Menus and cards (shared by groups 4 and 5) -------------------------- *
 * A menu the core wrote: a title, a message and items with stable ids the
 * shell sends back. A snapshot, valid until freed. */
typedef struct dmc_menu_item {
    int id;
    const char* label;
    const char* icon;            /* a glyph for square shortcuts; "" for rows */
} dmc_menu_item;

typedef struct dmc_menu dmc_menu;
const char* dmc_menu_title(const dmc_menu* menu);
const char* dmc_menu_message(const dmc_menu* menu);
size_t dmc_menu_count(const dmc_menu* menu);
const dmc_menu_item* dmc_menu_at(const dmc_menu* menu, size_t index);  /* NULL past the end */
/* Item ids the menu marks: ready (the archive is loaded) / warn (another stage's). */
bool dmc_menu_ready(const dmc_menu* menu, int id);
bool dmc_menu_warn(const dmc_menu* menu, int id);
void dmc_menu_free(dmc_menu* menu);

/* ---- Group 4: stages, the base room, collision ---------------------------- *
 * The base room, its effects and the stage configurations are the core's
 * own state, not a session's (stage_room / stage_markers, each with its own
 * lock): those calls take no session. `slot` is 0 for the base room's set,
 * 1 for the opened stage's (stage_slot.h). */

/* The base room every model stands in: a stNNN file read from `bytes`.
 * Returns the core's one-line detail, NULL when it is not a room. */
char* dmc_room_load(const char* name, const uint8_t* bytes, size_t size);
void dmc_room_clear(void);
void dmc_room_set_broken(bool broken);
size_t dmc_room_spot_count(void);
size_t dmc_room_collision_source_count(void);
/* The room draws animated set objects for this session's view. */
bool dmc_room_animated(const dmc_session* session);

/* The base room's spawn points (its configuration's), by title. */
dmc_strings* dmc_base_spawn_points(void);
/* Stands the model on spawn point `index` (-1: the room's own floor spot). */
bool dmc_place_at_spawn(int index);

typedef struct dmc_base_spot {
    bool spawn;                  /* a configuration's spawn point, not a floor spot */
    int index;                   /* -1 when there is none */
    int count;
    char* title;
} dmc_base_spot;
/* "Next spot": the next spawn point, else the next floor spot. */
dmc_base_spot dmc_next_base_spot(void);
void dmc_base_spot_free(dmc_base_spot* spot);

/* A new base room was loaded: which of the current effect bank and
 * configuration stay, and which files of its own stage to look for. */
typedef struct dmc_room_change {
    bool keep_effects;
    bool keep_config;
    char* find_effects;
    char* find_config;
} dmc_room_change;
dmc_room_change dmc_after_new_room(const char* room, const char* effects, const char* config);
void dmc_room_change_free(dmc_room_change* change);
/* What a room preset square shows under its number ("st001"; "" none). */
char* dmc_preset_label(const char* room);
/* The base room's Stage Ops (room, effect bank, configuration, sounds). */
dmc_menu* dmc_base_room_menu(bool room_loaded);

/* A stage's sound bank (se\snd_rNNN.pac: the fourth archive of the stage's
 * row in dmc3.exe's stage table, 0x1405C4AA8) onto slot `slot`: its VAG's
 * sounds. Returns the core's detail ("31 sounds"), NULL when it holds none. */
char* dmc_room_sounds_load(const char* name, const uint8_t* bytes, size_t size, int slot);
void dmc_room_sounds_clear(int slot);
/* The loaded sound bank's name ("" none), its sounds, and one as PCM. */
char* dmc_room_sounds_name(int slot);
dmc_menu* dmc_room_sound_menu(int slot);
/* The name of a stage's sound bank ("snd_r003.pac" for any st003 file), NULL none. */
char* dmc_stage_sound_archive(const char* stage_name);

/* A stage's effect bank onto slot `slot`; the core's detail, NULL when refused. */
char* dmc_room_effects_load(const char* name, const uint8_t* bytes, size_t size, int slot);
void dmc_room_effects_clear(int slot);
/* The game's common effect bank (static_effect.pac): one for the reader,
 * listed after each file's own effects and its stage's; a room's bank does
 * not replace it. The core's detail, NULL when refused. */
char* dmc_common_effects_load(const char* name, const uint8_t* bytes, size_t size);
void dmc_common_effects_clear(void);
/* The archive of another enemy whose effects the opened one starts too (role
 * "lender" of dmc_library_companions): kept until the next one, used only for
 * the archives that borrow from it. The core's detail, NULL when refused. */
char* dmc_lender_effects_load(const char* name, const uint8_t* bytes, size_t size);

/* A stNNNcfg.pac (or one member) as slot `slot`'s configuration. */
dmc_outcome dmc_stage_config_load(const char* name, const uint8_t* bytes, size_t size, int slot);
void dmc_stage_config_clear(int slot);
/* The effect bank and configuration a stage's files are named (false: not a stage name). */
bool dmc_stage_archives(const char* stage_name, char** effects, char** config);
/* Which slot a session draws into (0 base, 1 scene). */
int dmc_stage_slot(const dmc_session* session);
/* A stage session's start view: yaw, pitch, zoom. False for other sessions. */
bool dmc_stage_start_view(dmc_session* session, float out[3]);
/* "st006" for a stage session; "" otherwise. */
char* dmc_stage_stem(const dmc_session* session);

/* Collision of a stage (HITS) or a model's attacks (hitboxes). */
size_t dmc_stage_collision_source_count(const dmc_session* session);

typedef struct dmc_collision_kind {
    uint32_t flags;
    size_t count, floors, walls, ceilings;
    uint32_t rgb;                /* its drawing colour, 0xRRGGBB */
} dmc_collision_kind;
/* The kinds of HITS the session shows; returns how many there are, writes
 * at most `capacity`. */
size_t dmc_collision_kinds(const dmc_session* session, dmc_collision_kind* out, size_t capacity);
/* The attack ids with hitboxes; returns how many there are, writes at most `capacity`. */
size_t dmc_collision_attack_ids(const dmc_session* session, int* out, size_t capacity);
/* Shows only `attack`'s hitboxes (-1: all); the core's description, "" when refused. */
char* dmc_select_collision_attack(dmc_session* session, int attack);

/* The character collision entries by what their shapes do (API v5), the
 * bits of an entry's mask (dmc3.exe 0x1402CCD60 / 0x14005A7F0 / 0x14005B180): */
enum {
    DMC_COLLISION_HIT  = 1,  /* strikes the other factions (hitbox) */
    DMC_COLLISION_HURT = 2,  /* can be struck by any kind (hurtbox) */
    DMC_COLLISION_PUSH = 4   /* keeps bodies apart (push box) */
};
/* Shows only the entries with one of `roles` (0: all) and all of them;
 * dmc_collision_attack_ids then lists those. The core's description, "" when
 * the session has no character collision. */
char* dmc_select_collision_roles(dmc_session* session, uint32_t roles);

typedef struct dmc_report_group {
    int64_t rgb;                 /* 0xRRGGBB, -1 when the group has no colour */
    const char* heading;
    const char* lines;           /* the group's lines joined by '\n' */
} dmc_report_group;
typedef struct dmc_report dmc_report;
/* The stage's collision report, or the attack one (`attack`). */
dmc_report* dmc_collision_report(const dmc_session* session, bool attack);
const char* dmc_report_title(const dmc_report* report);
const char* dmc_report_summary(const dmc_report* report);
size_t dmc_report_group_count(const dmc_report* report);
const dmc_report_group* dmc_report_group_at(const dmc_report* report, size_t index);
void dmc_report_free(dmc_report* report);

/* A configuration marker's card: title, name/value rows and its buttons. */
typedef struct dmc_card dmc_card;
dmc_card* dmc_marker_card(int marker);   /* NULL when the marker has no card */
const char* dmc_card_title(const dmc_card* card);
size_t dmc_card_row_count(const dmc_card* card);
bool dmc_card_row(const dmc_card* card, size_t index, const char** name, const char** value);
const dmc_menu* dmc_card_actions(const dmc_card* card);  /* owned by the card */
void dmc_card_free(dmc_card* card);
/* A card button; "Open file" hands the file back in *opened (the caller's,
 * closed with dmc_close) with DMC_STEP_OPEN_SESSION. */
dmc_outcome dmc_run_card_action(int marker, int id, dmc_session** opened);

/* ---- A phone as the camera (spider/phone_camera.h) --------------------------
 * One for the program. While the window is open the shell shows
 * dmc_phone_menu's message and buttons (asked for again about twice a second)
 * and, when there is one, the code's picture above them; a button goes back
 * through dmc_phone_press. */
enum { DMC_PHONE_OFF = 0, DMC_PHONE_WAITING = 1, DMC_PHONE_ASKING = 2, DMC_PHONE_CONNECTED = 3, DMC_PHONE_SILENT = 4, DMC_PHONE_ENDED = 5 };
int dmc_phone_state(void);
dmc_menu* dmc_phone_menu(void);
void dmc_phone_press(int id);
dmc_image* dmc_phone_code(int pixels_per_module);   /* NULL: none to show */
/* The phone's own Reader as the camera in the hand: the link its browser hands
 * over ("dmcreader://join/..."). `hand`: this device can follow its own steps
 * and turns; its menu then has DMC_PHONE_HAND and DMC_PHONE_FINGERS, which the
 * shell answers by turning walking and the gyroscope on or off. False: no such
 * link; the menu says why. State, menu and press are then this side's. */
enum { DMC_PHONE_HAND = 6, DMC_PHONE_FINGERS = 7 };
bool dmc_phone_join(const char* link, bool hand);
/* What the shell shows, for dmc_phone_sync. */
typedef struct dmc_phone_here {
    const char* file;            /* the opened archive's name; "" while something inside it, or nothing, is shown */
    int look;                    /* the row of dmc_variant_names shown */
    int width, height;           /* of the view, as drawn */
    bool room_shown;
    bool recording;              /* a film is being recorded here */
} dmc_phone_here;
typedef struct dmc_phone_changed {
    bool view;                   /* the view changed: draw it */
    bool flying;                 /* the camera stands at its own eye now, as after dmc_fly_enter */
    bool motion;                 /* another motion was loaded; `clock` is its */
    bool clock;                  /* `clock` stands elsewhere, plays or stopped */
    bool record;                 /* the phone's button: start the recording, asking for nothing here, or end it */
    int look;                    /* show this look; -1: as it is */
    char* open;                  /* find this file and open it, or NULL */
    char* say;                   /* a line for the user, or NULL */
} dmc_phone_changed;
/* With every frame from the start of a session to its end, `session` NULL when
 * nothing is open: the phone's fingers or its hand onto `view`, what plays onto
 * `clock`. Free the answer with dmc_phone_changed_free. */
dmc_phone_changed dmc_phone_sync(dmc_session* session, double seconds, const dmc_phone_here* here, dmc_playback* clock, dmc_view* view);
void dmc_phone_changed_free(dmc_phone_changed* changed);
/* This device in the hand, joined to another: it needs no file, and while
 * dmc_phone_looks_through its screen shows the picture drawn over there. The
 * sensors and the fingers go to the core, which moves that camera. */
bool dmc_phone_looks_through(void);
/* The newest picture, a JPEG, when it is newer than *number (0 at first); a
 * photo taken over there, once, to be saved here. NULL: none. Both are freed
 * with dmc_phone_bytes_free. */
uint8_t* dmc_phone_picture(int64_t* number, size_t* size);
uint8_t* dmc_phone_photo(size_t* size);
void dmc_phone_bytes_free(uint8_t* bytes);
void dmc_phone_turn(float heading, float elevation, float roll); /* radians; to the right, up, clockwise */
void dmc_phone_rest(void);                                       /* the sensors stopped */
void dmc_phone_step(float forward, float right, float up);       /* metres walked, as the device faces */
/* Every finger on the glass now; none: all lifted. */
void dmc_phone_touch(const dmc_finger* fingers, size_t count, float width, float height);
dmc_menu* dmc_phone_tools(void);                                 /* the buttons over the picture */
void dmc_phone_tool(int id);

/* A program with a scene of its own (Blender) as the side with the scene. Its
 * camera is a matrix of 16 numbers by columns, right, up, back, eye, in
 * Blender's axes (Z up); `scale`: its units for a metre walked. */
enum { DMC_SCENE_CAMERA = 1, DMC_SCENE_PLAY = 2, DMC_SCENE_NEXT = 4, DMC_SCENE_BEFORE = 8, DMC_SCENE_PHOTO = 16, DMC_SCENE_RECORD = 32 };
typedef struct dmc_phone_scene {
    const char* name;            /* what the phone reads */
    float matrix[16];
    float half_tangent;          /* of half the angle over the picture's shorter side */
    float scale;
    float reach;                 /* how far away what it looks at is, in its units */
    bool playing, recording;
} dmc_phone_scene;
/* With every step of the program, with the camera as it is now: DMC_SCENE_*
 * bits; with DMC_SCENE_CAMERA `matrix` and `half_tangent` are changed. */
unsigned dmc_phone_scene_sync(double seconds, dmc_phone_scene* scene);
/* The longest side of a picture wanted now, 0: none; and one, RGBA, its rows
 * from the bottom up when `upward`. */
int dmc_phone_wants_picture(void);
void dmc_phone_show(const uint8_t* rgba, int width, int height, bool upward);
/* What the code says, while it waits (dmc_string_free); a secret, never to be
 * logged. NULL: no code is shown. */
char* dmc_phone_link(void);
/* The answer to DMC_SCENE_PHOTO. */
void dmc_phone_show_photo(const uint8_t* rgba, int width, int height, bool upward);

/* ---- What is open, in Blender (spider/blender.h) ------------------------------ */
typedef struct dmc_handoff dmc_handoff;
/* A copy for Blender: glTF, notes, the script Blender runs. `frame`: where the
 * motion that is on stands, NaN without one. */
dmc_handoff* dmc_blender_make(dmc_session* session, const char* name, float frame);
void dmc_handoff_free(dmc_handoff* handoff);
const char* dmc_handoff_message(const dmc_handoff* handoff);
/* The model alone (.glb), to save or share; false when there is none. */
bool dmc_handoff_model(const dmc_handoff* handoff, const char** name, const uint8_t** bytes, size_t* size);
/* Into a folder (made, or used again). NULL: done; else why not. */
char* dmc_handoff_write(const dmc_handoff* handoff, const char* folder);
/* A computer's Blender: `chosen` (a program, a folder, a Mac application) or
 * where it installs itself. NULL: not found. */
char* dmc_blender_find(const char* chosen);
/* Starts it on such a folder. NULL: started; else why not. */
char* dmc_blender_open(const char* program, const char* folder);
/* What it said when it was done; NULL while it works. */
char* dmc_blender_result(const char* folder);

/* ---- Group 5: the companion menu, effects, sounds -------------------------- */

/* What only the shell knows when it asks for the menu. */
typedef struct dmc_shell_facts {
    bool root_scene;             /* nothing navigated into */
    bool assembled_pac_source;   /* the assembled PAC's document is kept */
    bool stage_source;           /* the stage archive's document is kept */
    bool room_loaded;
    bool room_shown;
    bool recording;              /* a video of the view is being recorded */
    bool stage_sounds;           /* the shell picks a stage's sound bank (snd_rNNN.pac) */
} dmc_shell_facts;

/* The base room's Stage Ops with the shell's facts (stage_sounds: the Sounds
 * row offers adding one); dmc_base_room_menu is this without them. */
dmc_menu* dmc_base_room_menu_facts(const dmc_shell_facts* facts);

typedef enum dmc_companion_part {
    DMC_COMPANION_SHORTCUTS = 0, /* squares with a glyph */
    DMC_COMPANION_ROWS = 1,
    DMC_COMPANION_MORE = 2,      /* under a folded "Other actions" row */
    DMC_COMPANION_STAGE_OPS = 3  /* the four archives of a stage (dmc_menu_ready / _warn) */
} dmc_companion_part;

typedef struct dmc_companion dmc_companion;
/* The menu of what can be done with the session now, decided by the core. */
dmc_companion* dmc_companion_menu(const dmc_session* session, const dmc_shell_facts* facts);
const dmc_menu* dmc_companion_get(const dmc_companion* menu, int part);  /* owned by the companion */
/* A shortcut drawn dimmed (the room while hidden). */
bool dmc_companion_dimmed(const dmc_companion* menu, int id);
void dmc_companion_free(dmc_companion* menu);
/* An item chosen; a file it opens comes back in *opened (the caller's). */
dmc_outcome dmc_run_companion_action(dmc_session* session, int id, dmc_session** opened);

/* Every action of the archive's scripts (stage_actions action_menu): its
 * number, length, motion and the effects it starts; dmc_load_action plays row
 * `id` of it. */
dmc_menu* dmc_action_menu(const dmc_session* session);
char* dmc_load_action(dmc_session* session, int id);
/* Every effect the view can play, and playing one (or stopping, id -1). */
dmc_menu* dmc_effect_menu(const dmc_session* session);
dmc_outcome dmc_play_effect(dmc_session* session, int id);

/* The session's sounds (a VAG's chunks) and one of them as 16-bit PCM. The
 * shell plays the samples; `message` is the core's line when there are none. */
dmc_menu* dmc_sound_menu(const dmc_session* session);

typedef struct dmc_pcm {
    uint32_t sample_rate;
    size_t sample_count;
    int16_t* samples;            /* mono */
    char* message;
} dmc_pcm;
dmc_pcm dmc_sound_pcm(const dmc_session* session, int index);
void dmc_pcm_free(dmc_pcm* pcm);
/* One sound of the base room's (slot 0) or opened stage's (1) sound bank. */
dmc_pcm dmc_room_sound_pcm(int slot, int index);

/* ---- Group 6: cutscenes (demo) ------------------------------------------- */

/* The camera cuts with the cutscene's director (the shell may vibrate on cuts). */
bool dmc_camera_follows_cuts(const dmc_session* session);
/* The cutscene's mixed sound the shell streams: rate and channels (false: none). */
bool dmc_cutscene_audio_format(const dmc_session* session, uint32_t* sample_rate, uint32_t* channels);
/* The sample frame that plays at motion frame `frame`. */
int64_t dmc_cutscene_audio_position(const dmc_session* session, float frame);
/* Reads up to `frames` sample frames from `position` into `out` (interleaved,
 * `capacity` int16 values); returns the values written. */
size_t dmc_cutscene_audio_read(const dmc_session* session, int64_t position, size_t frames, int16_t* out,
                               size_t capacity);

/* A character beyond ASCII for a shell that draws its text itself (Japanese,
 * Chinese, accented Latin, Greek, Cyrillic; text_glyphs.h): a 0 / 1 byte per
 * pixel, `side` x `side` of them, in `out`. `wide`: it takes two cells. False:
 * the font lacks it. */
bool dmc_text_glyph(uint32_t code, int side, uint8_t* out, bool* wide);

/* A lossless WebP file of a picture (RGBA, tight rows), for the shells whose
 * system writes none. False: it could not be written, or a side is over 16383. */
bool dmc_write_webp(const char* path, const uint8_t* rgba, int width, int height);

/* The sound of a recorded film (spider/film_sound.h): 48 kHz, stereo, 16 bits.
 * `play`: a sound begins in the film; `read`: its next `frames` sample frames
 * into `out` (2 values each), the cutscene in step with `motion_frame`. */
#define DMC_FILM_SOUND_RATE 48000
#define DMC_FILM_SOUND_CHANNELS 2
typedef struct dmc_film_sound dmc_film_sound;
dmc_film_sound* dmc_film_sound_new(void);
void dmc_film_sound_free(dmc_film_sound* sound);
void dmc_film_sound_play(dmc_film_sound* sound, const int16_t* samples, size_t count, uint32_t sample_rate);
void dmc_film_sound_stop(dmc_film_sound* sound);
void dmc_film_sound_read(dmc_film_sound* sound, const dmc_session* session, float motion_frame, bool playing,
                         size_t frames, int16_t* out);

/* The subtitle shown now and how it is drawn (fractions of the view). */
typedef struct dmc_subtitle {
    char* text;                  /* lines joined by '\n' */
    float centre_x, top, size, alpha;
    uint8_t front[3], back[3];   /* text and outline colours */
} dmc_subtitle;
bool dmc_cutscene_subtitle(const dmc_session* session, dmc_subtitle* out);
void dmc_subtitle_free(dmc_subtitle* subtitle);
/* Takes the director's camera into the user's (fly eye there): yaw, pitch, zoom. */
bool dmc_cutscene_take_camera(dmc_session* session, float out[3]);
/* Vibration strength at `frame` (0 none). */
int dmc_cutscene_vibration(const dmc_session* session, float frame);
/* A cutscene's .ogg chosen by the user. */
dmc_outcome dmc_cutscene_sound_load(dmc_session* session, const char* name, const uint8_t* bytes, size_t size);

/* ---- Group 7: video of the view ------------------------------------------ */

/* A new recording starts (the motion blur forgets earlier frames). */
void dmc_video_begin(void);
/* The size a video frame of a view_width x view_height view is recorded at. */
bool dmc_video_frame_size(int view_width, int view_height, int* width, int* height);
/* One video frame into `rgba` (dmc_video_frame_size). Returns 0 on failure,
 * 1 drawn, 2 drawn but the motion could not be posed. */
int dmc_video_frame(dmc_session* session, int view_width, int view_height, const dmc_view* view, uint8_t* rgba,
                    size_t capacity);

/* ---- Group 8: the photo camera ------------------------------------------ *
 * Its settings and dials are the core's (spider/camera.h); the shell stores
 * the chosen option of each setting and gives them back in order. */

typedef struct dmc_camera_setting {
    int key;                     /* the setting's key (dials and follow-ups name it) */
    const char* id;              /* stable name the shell stores the choice under */
    const char* section;
    const char* label;
    const char* hint;
    size_t option_count;
    const char* const* options;
    int start;                   /* the starting option */
} dmc_camera_setting;

typedef struct dmc_camera_settings dmc_camera_settings;
dmc_camera_settings* dmc_camera_settings_list(void);
size_t dmc_camera_settings_count(const dmc_camera_settings* list);
const dmc_camera_setting* dmc_camera_settings_at(const dmc_camera_settings* list, size_t index);
void dmc_camera_settings_free(dmc_camera_settings* list);
/* The chosen option of each setting, in list order. */
void dmc_camera_set_choices(const int* choices, size_t count);

/* The dials of the camera bar: the setting each turns, its short name and value. */
typedef struct dmc_camera_dial {
    int key;
    const char* title;
    const char* value;           /* as a camera shows it: "ISO 400", "1/60" */
    size_t with_count;
    const int* with;             /* settings shown together with it */
} dmc_camera_dial;
typedef struct dmc_camera_dials dmc_camera_dials;
dmc_camera_dials* dmc_camera_dials_list(void);
size_t dmc_camera_dials_count(const dmc_camera_dials* list);
const dmc_camera_dial* dmc_camera_dials_at(const dmc_camera_dials* list, size_t index);
void dmc_camera_dials_free(dmc_camera_dials* list);

/* What changes with setting `key` set to `option` (a camera's M dial, ...). */
typedef struct dmc_camera_follow_up {
    char* message;
    size_t count;
    int* keys;
    int* options;
} dmc_camera_follow_up;
bool dmc_camera_follow_up_of(int key, int option, dmc_camera_follow_up* out);
void dmc_camera_follow_up_free(dmc_camera_follow_up* follow_up);

/* How a picture (`video` false) or a video of a view is taken. */
typedef struct dmc_camera_plan {
    int width, height;
    int format;                  /* picture: PNG 0, JPEG 1, WebP 2, DNG 3, DNG+JPEG 4; video: AVC 0, HEVC 1 */
    int quality;                 /* picture 0..100; video bits per second */
    int fps, keyframe_ms, limit_seconds, timer_seconds, burst;
    bool subtitles;
} dmc_camera_plan;
dmc_camera_plan dmc_camera_plan_of(bool video, int view_width, int view_height);

/* Taking pictures as the settings say (spider/picture_run.h): the self-timer,
 * a burst, the files' names. The shell keeps the run, says how much time has
 * passed and takes the picture when told to. */
typedef struct dmc_picture_run {
    int format, quality; /* as dmc_camera_plan's */
    int shots, taken;
    float wait;          /* seconds to the next picture */
} dmc_picture_run;
/* `raw`: a RAW picture whatever the settings' format is. */
dmc_picture_run dmc_picture_begin(int view_width, int view_height, bool raw);
bool dmc_picture_running(const dmc_picture_run* run);
/* True: take picture number run->taken now. Else `line`, when not null, gets
 * the timer's count when it changes (freed with dmc_string_free), or null. */
bool dmc_picture_advance(dmc_picture_run* run, float seconds, char** line);
/* ".png", ".jpg", ".webp" or ".dng"; not freed. */
const char* dmc_picture_extension(int format);
/* The file of picture `number` of a burst: the first keeps the name. */
char* dmc_picture_file(const char* name, int number);
/* The shell's line of a saved picture, with its place in the burst. */
char* dmc_picture_line(const dmc_picture_run* run, const char* saved);

/* Focus: at a point of the view, the AF lock, the focus ring; each returns
 * the core's line ("" when nothing is in focus there). */
char* dmc_camera_focus_at(const dmc_session* session, int width, int height, const dmc_view* view, float x, float y);
char* dmc_camera_focus_lock(void);
char* dmc_camera_focus_ring(float steps);

/* The circular polarizer: whether two fingers turn it now, turning it, setting it. */
bool dmc_camera_polarizer_turnable(void);
float dmc_camera_polarizer_turn(float radians);
void dmc_camera_set_polarizer(float radians);

/* A RAW (DNG) picture written to the open file `fd`; with `developed`, also
 * the developed picture (RAW + JPEG), the caller's (dmc_image_free). */
bool dmc_capture_dng(dmc_session* session, int view_width, int view_height, const dmc_view* view, float motion_fps,
                     int fd, dmc_image** developed);

/* ---- Group 9: diagnostics, crash notes, texture re-encoding --------------- */

/* The commit the core was built from ("unknown" outside git). */
char* dmc_build_identity(void);
/* The settings line a benchmark report carries, from the stored values. */
char* dmc_benchmark_settings(const char* const* keys, const float* values, size_t count);
/* The session's diagnostics text, and one inspection topic (1 UV, 2 meshes, 3 hierarchy, 4 lights). */
char* dmc_diagnostics(const dmc_session* session);
char* dmc_inspect(const dmc_session* session, int topic);
/* The native crash note: where it is written, and what the app is doing now
 * (the note's "Doing:" line). Async-signal-safe once installed. */
void dmc_crash_install(const char* path);
void dmc_crash_context(const char* text);
/* Ends the process with SIGABRT, to try the crash note (a debug menu's). */
void dmc_test_crash(void);
/* The textures the model is drawn with, and pictures of your own over them
 * (texture_override.h): see a modded costume without repacking. Nothing is
 * written; restore brings the original back. */
size_t dmc_texture_count(const dmc_session* session);
/* Slot `slot`: its size, whether a picture is shown over it and that
 * picture's name (*override_name: free with dmc_string_free; may be NULL). */
bool dmc_texture_info(const dmc_session* session, size_t slot, int* width, int* height, bool* overridden,
                      char** override_name);
/* Slot `slot` as drawn (max_side > 0: scaled to fit, for thumbnails), or its
 * original with `original`. NULL when there is no such slot. */
dmc_image* dmc_texture_image(const dmc_session* session, size_t slot, int max_side, bool original);
/* A PNG or DDS file over slot `slot`. False with *message (free with
 * dmc_string_free) saying why; on success *message names what was shown. */
bool dmc_texture_override(dmc_session* session, size_t slot, const char* name, const uint8_t* bytes, size_t size,
                          char** message);
/* The original back (slot SIZE_MAX: every slot). True when something changed. */
bool dmc_texture_restore(dmc_session* session, size_t slot);

/* The texture formats a model's textures can be re-encoded to (names the core
 * reads, labels the user reads; same order). */
dmc_strings* dmc_texture_format_names(void);
dmc_strings* dmc_texture_format_labels(void);
/* The model with its textures re-encoded to `format` (a name above); a new
 * session, the caller's. *detail (when given) receives the core's report. */
dmc_session* dmc_reencode_textures(const dmc_session* session, const char* format, bool force_dx10, char** detail);

/* ---- Decoded payloads for an engine (API v4) ----------------------------- */

/* For a host with its own file system (a game engine): it reads a container
 * through its VFS, opens it with dmc_open_source, maps a child with
 * dmc_child_meta, slices the child's bytes itself and passes them here. The
 * calls run the Reader's canonical parsers and return what an engine can
 * consume directly. Results are caller-owned copies: they keep no pointer
 * into the input bytes or into any session, and the input may be freed
 * after the call. Only dmc_child_* take the session lock (to find the
 * child); a result is read-only and may be read from any thread. Pixels are never re-encoded or decoded to RGBA:
 * a texture comes back as the block-compressed levels the file holds. */

typedef uint32_t dmc_pixel_format;  /* fixed width: values are uint32_t */
enum {
    DMC_PIXELS_BC1       = 1u,   /* 8-byte 4x4 blocks (DXT1) */
    DMC_PIXELS_BC2       = 2u,   /* 16-byte blocks (DXT2/DXT3) */
    DMC_PIXELS_BC3       = 3u,   /* 16-byte blocks (DXT4/DXT5) */
    DMC_PIXELS_BC4_UNORM = 4u,   /* 8-byte blocks */
    DMC_PIXELS_BC4_SNORM = 5u,
    DMC_PIXELS_BC5_UNORM = 6u,   /* 16-byte blocks */
    DMC_PIXELS_BC5_SNORM = 7u,
    DMC_PIXELS_BC6H_UF16 = 8u,
    DMC_PIXELS_BC6H_SF16 = 9u,
    DMC_PIXELS_BC7       = 10u
};

typedef struct dmc_texture_level {
    uint32_t width;              /* pixels, at least 1 */
    uint32_t height;
    uint32_t row_bytes;          /* bytes of one row of 4x4 blocks */
    uint32_t block_rows;         /* rows of blocks: size == row_bytes * block_rows */
    uint64_t offset;             /* into dmc_texture.bytes */
    uint64_t size;
} dmc_texture_level;

typedef struct dmc_texture {
    uint32_t width;              /* level 0 */
    uint32_t height;
    uint32_t mip_count;          /* entries in `levels`, at least 1 */
    dmc_pixel_format format;
    uint32_t block_bytes;        /* 8 or 16 */
    uint8_t srgb;                /* a DX10 *_SRGB format */
    uint8_t premultiplied;       /* legacy DXT2 / DXT4 */
    uint8_t wrapped;             /* 1: the input was a 0x70-byte texture descriptor followed by the DDS */
    uint8_t reserved;
    const dmc_texture_level* levels;  /* level 0 first */
    const uint8_t* bytes;        /* every level, back to back, exactly as the DDS stores them */
    uint64_t size;
} dmc_texture;

/* A texture from a DDS file, or from a wrapped texture: a TEX slot (a
 * 0x70-byte texture descriptor whose declared size is exactly the DDS that
 * follows). NULL when the bytes are neither or the DDS is not a block format
 * the Reader reads; *error (when given; free with dmc_string_free) says why. */
dmc_texture* dmc_texture_decode(const uint8_t* bytes, size_t size, char** error);
void dmc_texture_free(dmc_texture* texture);
/* Child `index` of `parent` decoded the same way, from the bytes the Reader
 * itself holds for it. Use these when the archive's slots are stored
 * compressed: dmc_child_meta's span is then in the inflated archive the
 * Reader rebuilt, not in the file's bytes, so a host cannot slice the file.
 * Works for archives opened with dmc_open_source and children opened from
 * them with dmc_open_child; NULL with *error otherwise. */
dmc_texture* dmc_child_texture(const dmc_session* parent, size_t index, char** error);

/* An effect bank (FXBANK: a PNST whose slot 0 is the `<kind> <id>` manifest
 * and slot 1 the PNST of records), as the game's bank loader walks it. */
typedef struct dmc_effect_bank dmc_effect_bank;

typedef struct dmc_effect_record {
    char kind;                   /* manifest letter 'A'..'Z' */
    uint16_t id;                 /* (kind, id) is the loader's identity, not a file name */
    uint32_t slot;               /* record slot in the inner PNST */
    uint64_t offset;             /* the record's bytes, relative to the bank bytes parsed */
    uint64_t length;             /* 0 when the slot is empty */
    uint64_t companion_offset;   /* M only: the next slot (16-byte companion) */
    uint64_t companion_length;
    uint8_t registered;          /* 1 when the game's loader registers this kind (A C E G M P T V) */
} dmc_effect_record;

/* NULL when the bytes are no effect bank; *error (when given) says why. The
 * bank keeps its own copy of the bytes. */
dmc_effect_bank* dmc_effect_bank_parse(const uint8_t* bytes, size_t size, char** error);
/* Child `index` of `parent` as an effect bank (see dmc_child_texture). */
dmc_effect_bank* dmc_child_effect_bank(const dmc_session* parent, size_t index, char** error);
void dmc_effect_bank_free(dmc_effect_bank* bank);
size_t dmc_effect_bank_count(const dmc_effect_bank* bank);
/* Record `index` in manifest order; false (and *out zeroed) past the end. */
bool dmc_effect_bank_record(const dmc_effect_bank* bank, size_t index, dmc_effect_record* out);
/* The first record with this (kind, id); false when there is none. */
bool dmc_effect_bank_find(const dmc_effect_bank* bank, char kind, uint16_t id, size_t* index);

/* Typed views of one record. Each returns NULL / false when the record is
 * not of that kind or too short for the view. Fields are the ones the
 * game's consumers read; bytes the view does not name stay in the record
 * (offset / length above) for the host to read itself. */

/* T: the record's texture (a 0x70-byte descriptor, then a DDS with mips). */
dmc_texture* dmc_effect_texture(const dmc_effect_bank* bank, size_t index, char** error);

typedef struct dmc_sprite_frame {
    uint16_t x, y, w, h;         /* in the texture's pixels */
} dmc_sprite_frame;

/* A: a sprite animation over one T texture. */
typedef struct dmc_effect_sprite {
    uint8_t texture;             /* T id */
    uint8_t frame_time;          /* ticks per frame */
    uint8_t loop;
    uint8_t loop_frame;          /* the frame a looping animation restarts at */
    size_t frame_count;
    const dmc_sprite_frame* frames;
} dmc_effect_sprite;
dmc_effect_sprite* dmc_effect_sprite_get(const dmc_effect_bank* bank, size_t index);
void dmc_effect_sprite_free(dmc_effect_sprite* sprite);

/* E: one sprite effect. Groups whose `*_known` flag is 0 were not in the
 * record and hold defaults. */
typedef struct dmc_effect_sprite_desc {
    uint8_t mode;
    uint8_t animation_gate;      /* 1 with animation != 0xFFFF: draw through the A record */
    uint16_t texture;            /* T id */
    uint16_t animation;          /* A id, 0xFFFF none */
    dmc_sprite_frame rectangle;  /* used when no animation runs */
    int32_t lifetime_ticks;
    uint8_t lifetime_known;
    uint8_t held_by_parent;      /* lives until its parent retires it */
    uint8_t geometry_known;
    uint8_t colour_known;
    float size[3];               /* effect-local units */
    float pivot[3];
    float scale[3];
    float rotation_degrees[3];
    uint8_t orientation;
    uint8_t blend;               /* 2 additive, otherwise alpha */
} dmc_effect_sprite_desc;
bool dmc_effect_sprite_desc_get(const dmc_effect_bank* bank, size_t index, dmc_effect_sprite_desc* out);

/* V: a composite: child records placed with their own transforms. */
typedef struct dmc_effect_child {
    uint8_t kind;                /* 0 P, 1 E, 2 G, 3 V */
    uint16_t id;
    int16_t activation_offset;
    float translation[3];
    float rotation_degrees[3];
    float scale[3];
} dmc_effect_child;
typedef struct dmc_effect_composite {
    size_t count;
    const dmc_effect_child* children;
} dmc_effect_composite;
dmc_effect_composite* dmc_effect_composite_get(const dmc_effect_bank* bank, size_t index);
void dmc_effect_composite_free(dmc_effect_composite* composite);

/* G: a generator. Fields keep their record offsets as names: their
 * gameplay meaning is not settled, only that the game reads them. */
typedef struct dmc_effect_generator {
    uint8_t mode;
    uint8_t mode_30;
    uint8_t value_59;
    uint16_t c_id;               /* C record it spawns */
    uint16_t steps_40;
    int32_t value_18;
    int32_t value_20;
    float value_38;
    float value_3c;
    float value_50;
    float value_54;
} dmc_effect_generator;
bool dmc_effect_generator_get(const dmc_effect_bank* bank, size_t index, dmc_effect_generator* out);

/* P: a particle system's root: version, subtype (0..5) and its child
 * targets, as offsets into the record's bytes. */
typedef struct dmc_effect_particles {
    uint32_t version;
    uint8_t subtype;
    uint32_t root_offset;
    uint32_t list_offset;
    size_t target_count;
    const uint32_t* target_offsets;
} dmc_effect_particles;
dmc_effect_particles* dmc_effect_particles_get(const dmc_effect_bank* bank, size_t index);
void dmc_effect_particles_free(dmc_effect_particles* particles);

/* ---- The game folder (spider/game_library.h) ------------------------------
 * The shell walks the folder and gives each file's name, the folder it is in
 * and a handle of its own (a path, a document's address); the core says what
 * the files are and which belong together. */
typedef struct dmc_library dmc_library;
enum {
    DMC_LIBRARY_CHARACTERS = 0,
    DMC_LIBRARY_ENEMIES = 1,
    DMC_LIBRARY_WEAPONS = 2,
    DMC_LIBRARY_STAGES = 3,
    DMC_LIBRARY_CUTSCENES = 4,
    DMC_LIBRARY_OTHER = 5,
    DMC_LIBRARY_GROUPS = 6
};
#define DMC_LIBRARY_MAX_DEPTH 4 /* folders below the chosen one a shell walks */
dmc_library* dmc_library_new(void);
void dmc_library_free(dmc_library* library);
/* False when the library is full: the walk can stop. */
bool dmc_library_add(dmc_library* library, const char* name, const char* folder, const char* handle);
size_t dmc_library_count(const dmc_library* library);
/* The handle of the file of that name (any case), one in `near` first; NULL: none. */
char* dmc_library_find(const dmc_library* library, const char* name, const char* near_folder);
char* dmc_library_group_title(int group);
/* The archives of a group by name: a "file\tlabel\thandle" line each. */
dmc_strings* dmc_library_group(const dmc_library* library, int group);
/* NBZ volumes, read in place (spider/game_volume.h): one added to a library by
 * its path brings every file in it. Such a file's handle is a path under the
 * folder given to dmc_volume_cache (set once, at the start); the file is there
 * only after dmc_volume_fetch, which every shell calls before it reads a
 * handle: NULL when the path can be read now (also for any path that is no
 * volume's), else why not. Reads take a while: not for the UI thread. */
void dmc_volume_cache(const char* folder);
bool dmc_volume_is(const char* file_name);
char* dmc_volume_fetch(const char* path);
/* The folder of the volume a path or folder is inside of; NULL: of none. */
char* dmc_volume_home(const char* path);
/* Whether a path is one of a volume's files, there or not. */
bool dmc_volume_is_inside(const char* path);
/* The volumes of a library, "name\tdetail" lines; the detail says why the game
 * or the Reader leaves one out. */
dmc_strings* dmc_library_volumes(const dmc_library* library);
/* Every file, loose or in a volume, whose name or path has all the words of
 * `text` (NULL: all), at most `limit` "title\tdetail\thandle" lines by name;
 * `total` (may be NULL): how many there are. */
dmc_strings* dmc_library_search(const dmc_library* library, const char* text, size_t limit, size_t* total);
/* What comes with the archive `opened`, found or not: a
 * "role\tfile\tlabel\tstart\thandle" line each. Roles: weapon, motions, dt,
 * effects, config, sounds, lender, common; start 1: added as the file opens; the
 * handle is empty when the library has no such file. */
dmc_strings* dmc_library_companions(const dmc_library* library, const char* opened, const char* near_folder);
/* An opened character's kit in menu order, with what is put on (`loaded`: file
 * names, one a line, the devil-trigger body too):
 * "title\tlabel\tfile\tstart\tdt\ton\thandle" lines; an empty handle: not found. */
dmc_strings* dmc_kit(const dmc_library* library, const char* opened, const char* near_folder, const char* loaded);

/* ---- What is put on around a character (spider/orb_weaver.h) ----------------
 * Its weapons, motions, a Devil Trigger body and its look. A shell keeps one of
 * these. dmc_weave_start .. dmc_weave_step only propose a set and answer true
 * when there is one: open the files of dmc_weave_pacs in their order, assemble
 * them with dmc_weave_look_now, and answer with dmc_weave_settle when the scene
 * stands or dmc_weave_refuse (the file that could not be read, or NULL) when it
 * does not: then what was on before is on still. False: nothing to assemble.
 * dmc_weave_says is a line for the user about the last step; may be "". */
typedef struct dmc_weave dmc_weave;
dmc_weave* dmc_weave_new(void);
void dmc_weave_free(dmc_weave* weave);
/* Another character is open (NULL or "": none); nothing is put on. */
void dmc_weave_open(dmc_weave* weave, const char* name, const char* handle);
/* The kit out of the game's files, lines as of dmc_kit; the steps below take
 * from the last one. NULL when the weave or library is NULL. */
dmc_strings* dmc_weave_offer(dmc_weave* weave, const dmc_library* library, const char* near_folder);
bool dmc_weave_start(dmc_weave* weave);                    /* what it starts with */
bool dmc_weave_whole(dmc_weave* weave);                    /* the whole kit, no Devil Trigger */
bool dmc_weave_toggle(dmc_weave* weave, const char* file); /* one PAC of the kit on or off */
bool dmc_weave_add(dmc_weave* weave, const char* name, const char* handle); /* by hand; several in a row make one set */
bool dmc_weave_look(dmc_weave* weave, int look);           /* a row of dmc_variant_names */
bool dmc_weave_step(dmc_weave* weave, int by);             /* the looks round and round */
void dmc_weave_settle(dmc_weave* weave);
void dmc_weave_refuse(dmc_weave* weave, const char* unreadable_file);
/* "name\thandle" lines, the body first: the proposed set, else what is on. */
dmc_strings* dmc_weave_pacs(const dmc_weave* weave);
int dmc_weave_look_now(const dmc_weave* weave);
char* dmc_weave_title(const dmc_weave* weave);
char* dmc_weave_says(const dmc_weave* weave);

/* ---- The base rooms (spider/base_rooms.h) ----------------------------------
 * The stage around a model: five the user keeps and switches between. The
 * core decides what is kept, loaded together, left in place or removed for
 * good; the shell reads the files it is asked for and stores one text. */
typedef struct dmc_base_rooms dmc_base_rooms;
enum { DMC_ROOM_PART_ROOM = 0, DMC_ROOM_PART_EFFECTS = 1, DMC_ROOM_PART_CONFIG = 2, DMC_ROOM_PART_SOUNDS = 3 };
#define DMC_BASE_ROOMS 5
/* From the text stored before (NULL: empty). Text it cannot use is skipped. */
dmc_base_rooms* dmc_base_rooms_new(const char* text);
void dmc_base_rooms_free(dmc_base_rooms* rooms);
char* dmc_base_rooms_text(const dmc_base_rooms* rooms);
int dmc_base_rooms_chosen(const dmc_base_rooms* rooms); /* 1..DMC_BASE_ROOMS */
bool dmc_base_rooms_choose(dmc_base_rooms* rooms, int number);
/* The handle of the room a number keeps; empty: none. */
char* dmc_base_rooms_room(const dmc_base_rooms* rooms, int number);
/* Clears what is drawn and lists what the chosen number keeps, the room
 * first: "part\t\thandle" lines. Load each, then dmc_base_rooms_stand. */
dmc_strings* dmc_base_rooms_start(dmc_base_rooms* rooms);
/* Loads one archive; `keep`: the user picked it. *message: what happened. NULL:
 * refused. Else what comes with a room, to load with keep false:
 * "part\tfile\thandle" lines, the handle empty when the library has no such file. */
dmc_strings* dmc_base_rooms_load(dmc_base_rooms* rooms, const dmc_library* library, int part, const char* name,
                                 const char* handle, const char* folder, const uint8_t* bytes, size_t size, bool keep,
                                 char** message);
/* A part's X: it goes and stays away. Part -1: the room and all of its parts. */
void dmc_base_rooms_remove(dmc_base_rooms* rooms, int part);
void dmc_base_rooms_set_spawn(dmc_base_rooms* rooms, int index);
void dmc_base_rooms_stand(const dmc_base_rooms* rooms);
/* The archive of a part loaded now; empty: none. */
char* dmc_base_room_loaded(int part);

/* ---- The bar of view tools (spider/tool_bar.h) ---------------------------- */
enum {
    DMC_TOOL_OPEN = 1,
    DMC_TOOL_RESET = 2,
    DMC_TOOL_EXPORT_PNG = 3,
    DMC_TOOL_WIREFRAME = 4,
    DMC_TOOL_BONES = 5,
    DMC_TOOL_SHADOWS = 6,
    DMC_TOOL_HITBOXES = 7,
    DMC_TOOL_BODY_COLLISION = 8,
    DMC_TOOL_STAGE_COLLISION = 9,
    DMC_TOOL_SOUND = 10,
    DMC_TOOL_FLY = 11,
    DMC_TOOL_BREAK_ROOM = 12,
    DMC_TOOL_UV_MAPS = 13,
    DMC_TOOL_GAME_CAMERA = 14,
    DMC_TOOL_INFO = 15,
    DMC_TOOL_CAMERA_MODE = 16,
    DMC_TOOL_PICTURE = 17,
    DMC_TOOL_RAW_PICTURE = 18,
    DMC_TOOL_VIDEO = 19,
    DMC_TOOL_FOCUS_NEAR = 20,
    DMC_TOOL_FOCUS_FAR = 21,
    DMC_TOOL_FOCUS_LOCK = 22,
    DMC_TOOL_LEVEL = 23,
    DMC_TOOL_CAMERA_SETTINGS = 24,
    DMC_TOOL_BOUNDS = 25,
    DMC_TOOL_NORMALS = 26,
    DMC_TOOL_TILT_LEFT = 27,
    DMC_TOOL_TILT_RIGHT = 28,
    DMC_TOOL_POLARIZER = 29,
    DMC_TOOL_LIGHTS = 30,
    DMC_TOOL_LIGHT_BEFORE = 31,
    DMC_TOOL_LIGHT_NEXT = 32,
    DMC_TOOL_PLACES = 33,
    DMC_TOOL_FLAT = 34
};
/* The character's collision on the view: an attack's id, or one of these. */
#define DMC_HITBOXES_ALL (-1)
#define DMC_HITBOXES_HIDDEN (-2)
#define DMC_HITBOXES_BODY (-3)
typedef struct dmc_tool_facts {
    bool uv_view;
    bool wireframe;
    bool bones;
    bool shadows;
    bool bounds;
    bool normals;
    bool stage_collision;
    bool sound_playing;
    bool flying;
    bool info_shown;
    bool camera_tools; /* the photo camera's buttons belong in this bar */
    bool recording;
    int hitboxes;
} dmc_tool_facts;
/* The buttons this file has, in order (NULL session: Open): an
 * "id\tglyph\tname\thelp\tdetail\ton" line each. `detail` names what a long
 * press opens, empty for nothing; on 1: lit. */
dmc_strings* dmc_tool_bar(const dmc_session* session, const dmc_tool_facts* facts);
/* A button that switches something of the view on or off (wireframe, bones,
 * shadows, bounds, normals, stage collision): `render_flags` changes, and the
 * line to show comes back ("" for a button this file does not have). The base
 * room's collision sets the room's own flag too: show the room. */
char* dmc_press_switch(const dmc_session* session, int tool, uint32_t* render_flags);
/* The camera tools' steps: a degree of roll (way -1 or 1), an eighth of a
 * turn of the polarizer; the line to show. */
char* dmc_tilt_camera(int way);
char* dmc_turn_filter(void);
/* The light buttons, with the line to show: the lamps with how far each
 * shines, alone, hidden; and the next light (way 1) or the one before (-1),
 * which the view then turns about. Draw a new frame after either. */
char* dmc_lights_view(dmc_session* session);
char* dmc_lights_step(dmc_session* session, int way);
/* The Places button of a stage configuration (place_scene.h): all, each kind in
 * turn, hidden; the line to show. Draw a new frame after it. */
char* dmc_places_view(dmc_session* session);
/* The 2D / 3D button (flat_view.h): the plan from above, or the scene; the line
 * to show. Then show the session anew: flat, it is a picture. */
char* dmc_flat_view(dmc_session* session);
/* The next step of the hitbox button and of the body one from *view, selected
 * in the session; the message to show. Draw the collision unless *view
 * becomes DMC_HITBOXES_HIDDEN. */
char* dmc_next_hitboxes(dmc_session* session, int* view);
char* dmc_toggle_body_collision(dmc_session* session, int* view);

/* The C API's version: a shell checks it was built against the same core.
 * v3 adds dmc_child_meta; v4 adds the decoded payloads (dmc_texture_decode,
 * dmc_effect_bank_*); v5 dmc_select_collision_roles; v6 the stage sound bank
 * (dmc_room_sounds_*, dmc_room_sound_*, dmc_stage_sound_archive,
 * dmc_base_room_menu_facts, dmc_shell_facts.stage_sounds); v7 the game folder
 * (dmc_library_*); v8 the tool bar (dmc_tool_bar) and the base
 * rooms (dmc_base_rooms_*); v9 a phone that looks through this camera and a
 * program with a scene of its own (dmc_phone_*); v10 bare hands (dmc_hands_*); v11 NBZ
 * volumes and the search of a library (dmc_volume_*, dmc_library_search); v12 what is put on around a
 * character (dmc_weave_*) and dmc_add_models; v13 dmc_compare; v14 the bytes
 * and their map (dmc_bytes_*, dmc_file_map); v15 dmc_joints_text,
 * dmc_motion_events and dmc_related_files. A version check is necessary but not sufficient
 * when a shell may be loaded against an older dynamic library that does not
 * export the new symbol: link against the matching library or resolve the
 * symbol weakly before calling it. */
#define DMC_API_VERSION 15
int dmc_api_version(void);

/* ---- Hands before a camera (spider/hands.h) ------------------------------- */
/* Whatever finds hands in a picture hands over 21 points of each: wrist; thumb,
 * index, middle, ring and little finger, four each from the palm out. What they
 * do is decided here. */
typedef struct dmc_hand_seen {
    bool right;
    float score;
    float picture[21][2]; /* 0..1 to the right and down */
    float shape[21][3];   /* metres, about any point: right, down, away */
} dmc_hand_seen;
enum { DMC_HAND_NONE = 0, DMC_HAND_OPEN = 1, DMC_HAND_PALM = 2, DMC_HAND_POINT = 3, DMC_HAND_PINCH = 4, DMC_HAND_FIST = 5 };
typedef struct dmc_hand {
    bool there;
    int pose;            /* DMC_HAND_* */
    float pinch;         /* 0 apart .. 1 closed */
    float joints[21][3]; /* metres, in the space of `place` */
} dmc_hand;
typedef struct dmc_hands_done {
    dmc_hand hands[2];   /* left, right */
    bool aims;           /* a finger points or a pinch holds: the line below */
    float from[3], along[3];
    bool selects;        /* a short pinch was let go: at that line */
    int holds;           /* hands that hold the model */
    float move[3];       /* metres since the last step */
    float scale, turn;   /* two hands: times; radians counter-clockwise from above */
    float centre[3];     /* about which */
    bool menu, pause;    /* the open palm; the fist */
} dmc_hands_done;
/* With every picture looked at, also without a hand in it. `half_width` and
 * `half_height`: tangents of half the camera's angles; `place`: where it is, 16
 * numbers by columns, right, up, back, eye, metres. NULL: at the origin. */
dmc_hands_done dmc_hands_step(double seconds, const dmc_hand_seen* seen, size_t count, float half_width, float half_height, const float* place);
void dmc_hands_reset(void);

/* ---- Settings (spider/viewer_settings.h) --------------------------------- */

typedef enum dmc_setting_control {
    DMC_SETTING_CHOICE = 0,
    DMC_SETTING_SLIDER = 1,
    DMC_SETTING_SLOT = 2         /* a piece the shell draws itself; key names it */
} dmc_setting_control;

typedef enum dmc_setting_storage {
    DMC_STORE_BOOL = 0,
    DMC_STORE_INT = 1,
    DMC_STORE_FLOAT = 2
} dmc_setting_storage;

typedef struct dmc_setting_row {
    const char* key;
    const char* section;
    const char* label;
    int control;                 /* dmc_setting_control */
    int storage;                 /* dmc_setting_storage */
    size_t choice_count;
    const char* const* choices;
    const float* values;         /* the stored value of each choice */
    float fallback;              /* the stored value when nothing is stored */
    const char* hint;
    bool render_now;
    bool room_only;
} dmc_setting_row;

typedef struct dmc_settings dmc_settings;

dmc_settings* dmc_settings_schema(bool describe_device);
size_t dmc_settings_count(const dmc_settings* settings);
const dmc_setting_row* dmc_settings_row(const dmc_settings* settings, size_t index);
void dmc_settings_free(dmc_settings* settings);
size_t dmc_settings_selected(const dmc_setting_row* row, float stored);

typedef struct dmc_applied_settings {
    uint32_t render_flags;
    int max_side;
    int frame_ms;
    float speed;
    bool shadows;
    bool fast_preview;
    int mesh_line;
    int collision_line;
} dmc_applied_settings;

/* Sets the core's GPU state from the stored values; the rest is the view's. */
dmc_applied_settings dmc_apply_settings(const char* const* keys, const float* values, size_t count);

/* ---- The animation strip (spider/motion_strip.h) ------------------------- */

typedef struct dmc_script_button {
    int script_index;
    int slot;
    const char* label;
    const char* description;
} dmc_script_button;

typedef struct dmc_motion_card {
    const char* name;
    int library_index;
    int staged_index;
    int pack_slot;
    bool separator_before;
    const char* separator_description;
    const char* kind;
    const char* stem;
    const char* description;
    size_t script_count;
    const dmc_script_button* scripts;
} dmc_motion_card;

typedef struct dmc_motion_strip dmc_motion_strip;

dmc_motion_strip* dmc_motion_strip_build(const dmc_session* session, bool with_library,
                                         const char* const* staged, size_t staged_count);
size_t dmc_motion_strip_count(const dmc_motion_strip* strip);
const dmc_motion_card* dmc_motion_strip_card(const dmc_motion_strip* strip, size_t index);
void dmc_motion_strip_free(dmc_motion_strip* strip);

#ifdef __cplusplus
}
#endif

#endif /* DMC_READER_H */
