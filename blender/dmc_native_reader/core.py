"""The Reader's core, one library for every shell (app/src/main/cpp/capi/include/dmc_reader.h). Nothing is decided here."""
import ctypes, os, platform, sys

API_VERSION = 11


class Item(ctypes.Structure):
    _fields_ = [("id", ctypes.c_int), ("label", ctypes.c_char_p), ("icon", ctypes.c_char_p)]


class Image(ctypes.Structure):
    _fields_ = [("width", ctypes.c_int), ("height", ctypes.c_int), ("rgba", ctypes.POINTER(ctypes.c_uint8))]


class Scene(ctypes.Structure):
    _fields_ = [("name", ctypes.c_char_p), ("matrix", ctypes.c_float * 16), ("half_tangent", ctypes.c_float), ("scale", ctypes.c_float),
                ("reach", ctypes.c_float), ("playing", ctypes.c_bool), ("recording", ctypes.c_bool)]


class OpenResult(ctypes.Structure):
    _fields_ = [("session", ctypes.c_void_p), ("opened_as", ctypes.c_int), ("title", ctypes.c_void_p), ("room_effects", ctypes.c_bool)]


ALLOW, END = 3, 5                                          # the window's buttons used by name
OFF, WAITING, ASKING, CONNECTED, SILENT, ENDED = range(6)  # dmc_phone_state
CAMERA, PLAY, NEXT, BEFORE, PHOTO, RECORD = 1, 2, 4, 8, 16, 32

_library = None


def library_path():
    machine = platform.machine().lower()
    machine = "arm64" if machine in ("arm64", "aarch64") else "x64"
    folder, name = {"win32": ("windows", "dmc_reader.dll"), "darwin": ("macos", "libdmc_reader.dylib")}.get(sys.platform, ("linux", "libdmc_reader.so"))
    return os.path.join(os.path.dirname(os.path.abspath(__file__)), "lib", folder if folder == "macos" else folder + "-" + machine, name)


def load():
    global _library
    if _library is not None:
        return _library
    path = library_path()
    if not os.path.isfile(path):
        raise RuntimeError("this package has no core for " + sys.platform + " " + platform.machine())
    lib = ctypes.CDLL(path)
    text, size, session = ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p
    for name, result, *arguments in (
            ("dmc_api_version", ctypes.c_int),
            ("dmc_string_free", None, text),
            ("dmc_phone_state", ctypes.c_int),
            ("dmc_phone_menu", ctypes.c_void_p),
            ("dmc_menu_message", ctypes.c_char_p, ctypes.c_void_p),
            ("dmc_menu_count", size, ctypes.c_void_p),
            ("dmc_menu_at", ctypes.POINTER(Item), ctypes.c_void_p, size),
            ("dmc_menu_free", None, ctypes.c_void_p),
            ("dmc_phone_press", None, ctypes.c_int),
            ("dmc_phone_code", ctypes.POINTER(Image), ctypes.c_int),
            ("dmc_image_free", None, ctypes.POINTER(Image)),
            ("dmc_phone_link", text),
            ("dmc_phone_scene_sync", ctypes.c_uint, ctypes.c_double, ctypes.POINTER(Scene)),
            ("dmc_phone_wants_picture", ctypes.c_int),
            ("dmc_phone_show", None, ctypes.c_char_p, ctypes.c_int, ctypes.c_int, ctypes.c_bool),
            ("dmc_phone_show_photo", None, ctypes.c_char_p, ctypes.c_int, ctypes.c_int, ctypes.c_bool),
            ("dmc_open", OpenResult, ctypes.c_char_p, ctypes.c_char_p, size),
            ("dmc_close", None, session),
            ("dmc_blender_make", ctypes.c_void_p, session, ctypes.c_char_p, ctypes.c_float),
            ("dmc_handoff_free", None, ctypes.c_void_p),
            ("dmc_handoff_message", ctypes.c_char_p, ctypes.c_void_p),
            ("dmc_handoff_write", text, ctypes.c_void_p, ctypes.c_char_p)):
        function = getattr(lib, name)
        function.restype, function.argtypes = result, arguments
    if lib.dmc_api_version() != API_VERSION:
        raise RuntimeError("the core is of another version than the add-on")
    _library = lib
    return lib


def taken(pointer):
    """A string that is the caller's: copied and freed."""
    if not pointer:
        return ""
    text = ctypes.string_at(pointer).decode("utf-8", "replace")
    _library.dmc_string_free(pointer)
    return text


def state():
    return _library.dmc_phone_state() if _library is not None else OFF


def menu():
    """What the window says, and its buttons: (id, label)."""
    held = load().dmc_phone_menu()
    if not held:
        return "", []
    try:
        message = (_library.dmc_menu_message(held) or b"").decode("utf-8", "replace")
        rows = [_library.dmc_menu_at(held, i).contents for i in range(_library.dmc_menu_count(held))]
        return message, [(row.id, row.label.decode("utf-8", "replace")) for row in rows]
    finally:
        _library.dmc_menu_free(held)


def code(pixels_per_module):
    """The code's picture: (side, RGBA bytes from the top), or None."""
    held = load().dmc_phone_code(pixels_per_module)
    if not held:
        return None
    try:
        image = held.contents
        return image.width, ctypes.string_at(image.rgba, image.width * image.height * 4)
    finally:
        _library.dmc_image_free(held)
