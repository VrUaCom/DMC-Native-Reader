"""File > Import > DMC file: the model as the Reader assembles it, by the same copy it makes for Blender (spider/blender.h)."""
import json, math, os, tempfile
import bpy
from bpy_extras.io_utils import ImportHelper
from . import core


def bring(path):
    """Into the scene that is open. What came, in a line; RuntimeError says why not."""
    lib = core.load()
    with open(path, "rb") as source:
        data = source.read()
    name = os.path.basename(path)
    opened = lib.dmc_open(name.encode(), data, len(data))
    title = core.taken(opened.title)
    if not opened.session:
        raise RuntimeError("%s is not a file the Reader knows" % name)
    copy = None
    try:
        copy = lib.dmc_blender_make(opened.session, (title or name).encode(), math.nan)
        if not copy:
            raise RuntimeError("there was not enough memory for the copy")
        message = (lib.dmc_handoff_message(copy) or b"").decode("utf-8", "replace")
        with tempfile.TemporaryDirectory(prefix="dmc_") as folder:
            wrong = core.taken(lib.dmc_handoff_write(copy, folder.encode()))
            notes = os.path.join(folder, "handoff.json")
            if wrong or not os.path.isfile(notes):
                raise RuntimeError(wrong or message)
            with open(notes, encoding="utf-8") as source:
                model = json.load(source)["model"]
            bpy.ops.import_scene.gltf(filepath=os.path.join(folder, model))
            for image in bpy.data.images:
                if image.filepath and image.packed_file is None and folder in bpy.path.abspath(image.filepath):
                    image.pack()
        return name + ": " + message
    finally:
        if copy:
            lib.dmc_handoff_free(copy)
        lib.dmc_close(opened.session)


class DMC_OT_import(bpy.types.Operator, ImportHelper):
    bl_idname = "dmc.import_file"
    bl_label = "Import DMC file"
    bl_description = "A model, an enemy, a character or a room of Devil May Cry 3; the game's file is only read"
    bl_options = {"UNDO"}
    filter_glob: bpy.props.StringProperty(default="*.pac;*.mod;*.scm", options={"HIDDEN"})
    files: bpy.props.CollectionProperty(type=bpy.types.OperatorFileListElement, options={"HIDDEN", "SKIP_SAVE"})
    directory: bpy.props.StringProperty(subtype="DIR_PATH", options={"HIDDEN", "SKIP_SAVE"})

    def execute(self, context):
        paths = [os.path.join(self.directory, one.name) for one in self.files if one.name] or [self.filepath]
        came = 0
        for path in paths:
            try:
                self.report({"INFO"}, bring(path))
                came += 1
            except (OSError, RuntimeError, AttributeError) as problem:
                self.report({"ERROR"}, "%s: %s" % (os.path.basename(path), problem))
        return {"FINISHED"} if came else {"CANCELLED"}


def entry(self, _context):
    self.layout.operator(DMC_OT_import.bl_idname, text="DMC file (.pac, .mod, .scm)")


def register():
    bpy.utils.register_class(DMC_OT_import)
    bpy.types.TOPBAR_MT_file_import.append(entry)


def unregister():
    bpy.types.TOPBAR_MT_file_import.remove(entry)
    bpy.utils.unregister_class(DMC_OT_import)
