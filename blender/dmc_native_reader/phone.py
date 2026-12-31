"""A phone or a tablet in the hand as the scene's camera (the Reader's "Phone as camera"): the core carries it, this
hands it Blender's camera and the picture it sees, and keeps what is recorded as a take."""
import math, textwrap, time
import bpy, gpu
import bpy.utils.previews
from mathutils import Matrix
from . import core

STEP = 1.0 / 60.0


class Held:
    """What is remembered from one step to the next."""
    put = None            # the camera's name, matrix and lens as the phone last put them
    take = None           # [(frame, matrix, lens)] while recording
    photo = False
    handler = None
    said = ("", [])       # the window's message and buttons
    said_at = 0.0
    code = None           # what the preview shows
    previews = None
    line = ""


def tell(line):
    Held.line = line
    print("DMC Native Reader:", line)


# ---- Blender's camera -------------------------------------------------------

def camera_of(scene):
    if scene.camera is None or scene.camera.type != "CAMERA":
        made = bpy.data.objects.new("DMC camera", bpy.data.cameras.new("DMC camera"))
        made.location, made.rotation_euler = (0.0, -6.0, 1.6), (math.pi / 2.0, 0.0, 0.0)
        scene.collection.objects.link(made)
        scene.camera = made
        bpy.context.view_layer.update()
    return scene.camera


def half_tangent(camera, scene):
    """Of half the angle over the picture's shorter side."""
    if camera.data.type != "PERSP":
        return 0.5
    corners = camera.data.view_frame(scene=scene)
    wide = (max(c.x for c in corners) - min(c.x for c in corners)) / 2.0
    high = (max(c.y for c in corners) - min(c.y for c in corners)) / 2.0
    return min(wide, high) / max(-corners[0].z, 1e-9)


def reach(camera, context):
    """How far away what it looks at is: the active object, else a room's width."""
    thing = context.view_layer.objects.active
    if thing is None or thing == camera:
        return 5.0
    return max((thing.matrix_world.translation - camera.matrix_world.translation).length, 0.1)


def playing(context):
    return any(window.screen.is_animation_playing for window in context.window_manager.windows)


def view_area(context):
    """The 3D view the picture is drawn with: one that looks through a camera, else the largest."""
    found = [(window, area) for window in context.window_manager.windows for area in window.screen.areas if area.type == "VIEW_3D"]
    if not found:
        return None
    return max(found, key=lambda at: (at[1].spaces.active.region_3d.view_perspective == "CAMERA", at[1].width * at[1].height))


def play(context, on):
    if playing(context) == on:
        return
    at = view_area(context)
    window = at[0] if at else context.window_manager.windows[0]
    with context.temp_override(window=window, screen=window.screen):
        bpy.ops.screen.animation_play() if on else bpy.ops.screen.animation_cancel(restore_frame=False)


# ---- A take -----------------------------------------------------------------

def record(context):
    scene = context.scene
    if Held.take is None:
        Held.take = []
        play(context, True)
        tell("Recording the camera from frame %d." % scene.frame_current)
        return
    take, Held.take = Held.take, None
    play(context, False)
    keep_take(scene, camera_of(scene), take)


def keep_take(scene, camera, take):
    """The camera's way as keys in an action of its own; the ones before stay in the file."""
    if not take:
        return tell("Nothing was recorded.")
    names = []
    for thing in (camera, camera.data):
        data = thing.animation_data_create()
        if data.action is not None:
            data.action.use_fake_user = True
        data.action = bpy.data.actions.new("DMC take" if thing is camera else "DMC take lens")
        data.action.use_fake_user = True
        names.append(data.action.name)
    turn = {"QUATERNION": "rotation_quaternion", "AXIS_ANGLE": "rotation_axis_angle"}.get(camera.rotation_mode, "rotation_euler")
    before = None
    for frame, matrix, lens in take:
        camera.matrix_world = matrix
        if turn != "rotation_axis_angle":
            # The nearest of the ways to say the same turn: no spin between two keys.
            now = getattr(camera, turn).copy()
            if before is not None:
                now.make_compatible(before)
                setattr(camera, turn, now)
            before = now
        camera.data.lens = lens
        camera.keyframe_insert("location", frame=frame)
        camera.keyframe_insert(turn, frame=frame)
        camera.data.keyframe_insert("lens", frame=frame)
    tell("Kept %d frames (%d to %d) as the action \"%s\"." % (len(take), take[0][0], take[-1][0], names[0]))


# ---- With every step --------------------------------------------------------

def step():
    """The phone's moves onto the camera. A timer; None ends it."""
    try:
        return follow(bpy.context)
    except Exception as problem:
        tell("the phone was let go: %s" % problem)
        core.load().dmc_phone_press(core.END)
        close()
        return None


def follow(context):
    state = core.state()
    if state in (core.OFF, core.ENDED):
        if Held.take is not None:
            record(context)
        close()
        redraw(context)
        return None
    now = time.monotonic()
    if now - Held.said_at > 0.5:
        refresh()
        redraw(context)
    if state != core.CONNECTED:
        return STEP
    scene = context.scene
    camera = camera_of(scene)
    plays, frame = playing(context), scene.frame_current
    if Held.put is not None and Held.put[0] == camera.name and (plays or Held.take is not None):
        # An older take on this camera would move it while the scene plays: the hand goes on from its own place.
        matrix, lens = Held.put[1], Held.put[2]
        if camera.matrix_world != matrix:
            camera.matrix_world = matrix
            camera.data.lens = lens
    held = core.Scene(name=b"Blender", half_tangent=half_tangent(camera, scene), scale=scene.dmc_phone.scale, reach=reach(camera, context),
                      playing=plays, recording=Held.take is not None)
    world = camera.matrix_world.normalized()
    held.matrix[:] = [world[row][column] for column in range(4) for row in range(4)]
    asked = held.half_tangent
    said = core.load().dmc_phone_scene_sync(now, held)
    if said & core.CAMERA:
        values = list(held.matrix)
        camera.matrix_world = Matrix([values[row::4] for row in range(4)])
        if camera.data.type == "PERSP" and abs(held.half_tangent - asked) > 1e-4 * asked:
            camera.data.lens = max(1.0, camera.data.lens * asked / held.half_tangent)
        Held.put = (camera.name, camera.matrix_world.copy(), camera.data.lens)
    if said & core.PLAY:
        play(context, not plays)
    if said & core.BEFORE:
        scene.frame_set(scene.frame_start)
    if said & core.NEXT:
        ahead = frame + round(scene.render.fps / scene.render.fps_base)
        scene.frame_set(ahead if ahead <= scene.frame_end else scene.frame_start)
    if said & core.PHOTO:
        Held.photo = True
    if said & core.RECORD:
        record(context)
    elif Held.take is not None:
        if Held.take and frame < Held.take[-1][0]:
            record(context)  # the scene began anew: the take is whole
        elif not Held.take or frame > Held.take[-1][0]:
            Held.take.append((frame, camera.matrix_world.copy(), camera.data.lens))
        else:
            Held.take[-1] = (frame, camera.matrix_world.copy(), camera.data.lens)
    if Held.photo or core.load().dmc_phone_wants_picture() > 0:
        at = view_area(context)
        if at is not None:
            at[1].tag_redraw()
    return STEP


# ---- The picture ------------------------------------------------------------

def draw(context, camera, width, height):
    """The scene through its camera, as the 3D view shades it: RGBA from the bottom up."""
    offscreen = gpu.types.GPUOffScreen(width, height)
    try:
        graph = context.evaluated_depsgraph_get()
        offscreen.draw_view3d(context.scene, context.view_layer, context.space_data, context.region, camera.matrix_world.normalized().inverted(),
                              camera.calc_matrix_camera(graph, x=width, y=height), do_color_management=True)
        with offscreen.bind():
            pixels = gpu.state.active_framebuffer_get().read_color(0, 0, width, height, 4, 0, "UBYTE")
        pixels.dimensions = width * height * 4
        return bytes(pixels)
    finally:
        offscreen.free()


def on_draw():
    """In the 3D view's own drawing, where its graphics are at hand."""
    context = bpy.context
    at = view_area(context)
    if Held.busy or at is None or context.area != at[1] or core.state() != core.CONNECTED:
        return
    side = core.load().dmc_phone_wants_picture()
    if side <= 0 and not Held.photo:
        return
    camera = context.scene.camera
    if camera is None:
        return
    Held.busy = True
    try:
        shape = context.scene.render
        full = (max(64, int(shape.resolution_x * shape.pixel_aspect_x)), max(64, int(shape.resolution_y * shape.pixel_aspect_y)))
        if side > 0:
            part = min(1.0, side / max(full))
            width, height = (max(64, int(whole * part) & ~1) for whole in full)
            core.load().dmc_phone_show(draw(context, camera, width, height), width, height, True)
        if Held.photo:
            Held.photo = False
            part = min(1.0, 8192 / max(full))
            width, height = (max(64, int(whole * part)) for whole in full)
            core.load().dmc_phone_show_photo(draw(context, camera, width, height), width, height, True)
    except Exception as problem:
        tell("no picture: %s" % problem)
    finally:
        Held.busy = False


Held.busy = False


# ---- The panel --------------------------------------------------------------

def refresh():
    Held.said_at = time.monotonic()
    Held.said = core.menu()
    picture = core.code(4)
    if picture is None:
        Held.code = None
        return
    side, pixels = picture
    if Held.code == pixels:
        return
    if Held.previews is None:
        Held.previews = bpy.utils.previews.new()
    Held.previews.clear()
    shown = Held.previews.new("code")
    shown.image_size = (side, side)
    rows = [pixels[at:at + side * 4] for at in range(0, len(pixels), side * 4)]
    shown.image_pixels_float = [value / 255.0 for row in reversed(rows) for value in row]
    Held.code = pixels


def redraw(context):
    for window in context.window_manager.windows:
        for area in window.screen.areas:
            if area.type == "VIEW_3D":
                area.tag_redraw()


def begin():
    if Held.handler is None and not bpy.app.background:
        Held.handler = bpy.types.SpaceView3D.draw_handler_add(on_draw, (), "WINDOW", "POST_PIXEL")
    if not bpy.app.timers.is_registered(step):
        bpy.app.timers.register(step)


def close():
    Held.put, Held.photo, Held.code = None, False, None
    Held.said_at = 0.0
    if Held.handler is not None:
        bpy.types.SpaceView3D.draw_handler_remove(Held.handler, "WINDOW")
        Held.handler = None


class DMC_OT_phone(bpy.types.Operator):
    bl_idname = "dmc.phone"
    bl_label = "Phone as camera"
    bl_description = "A phone or a tablet with DMC Native Reader, walking and turning in your hand, is this scene's camera"
    bl_options = {"INTERNAL"}
    button: bpy.props.IntProperty()

    def execute(self, context):
        try:
            core.load().dmc_phone_press(self.button)
            refresh()
        except (OSError, RuntimeError, AttributeError) as problem:
            self.report({"ERROR"}, "The Reader's core did not load: %s" % problem)
            return {"CANCELLED"}
        begin()
        redraw(context)
        return {"FINISHED"}


class DMC_PT_phone(bpy.types.Panel):
    bl_label = "Phone as camera"
    bl_space_type = "VIEW_3D"
    bl_region_type = "UI"
    bl_category = "DMC"

    def draw(self, context):
        layout = self.layout
        if core.state() in (core.OFF, core.ENDED) and Held.said_at == 0.0:
            message, buttons = "A phone or a tablet in your hand is this scene's camera and shows what it sees. It needs DMC Native Reader 2.0.4 or newer and the same Wi-Fi.", [(1, "Show a code")]
        else:
            message, buttons = Held.said
        column = layout.column(align=True)
        letters = max(20, int(context.region.width / (7.0 * context.preferences.system.ui_scale)))
        for paragraph in message.split("\n"):
            for line in textwrap.wrap(paragraph, letters):
                column.label(text=line)
        if Held.code is not None and Held.previews is not None:
            layout.template_icon(icon_value=Held.previews["code"].icon_id, scale=11.0)
        for number, label in buttons:
            layout.operator(DMC_OT_phone.bl_idname, text=label).button = number
        layout.prop(context.scene.dmc_phone, "scale")
        if Held.take is not None:
            layout.label(text="Recording: %d frames" % len(Held.take), icon="REC")
        for line in textwrap.wrap(Held.line, letters):
            layout.label(text=line)


class DmcPhoneSettings(bpy.types.PropertyGroup):
    scale: bpy.props.FloatProperty(name="1 m walked", description="How many of this scene's units a metre walked moves the camera", default=1.0, min=0.001, max=1000.0)


classes = (DmcPhoneSettings, DMC_OT_phone, DMC_PT_phone)


def register():
    for one in classes:
        bpy.utils.register_class(one)
    bpy.types.Scene.dmc_phone = bpy.props.PointerProperty(type=DmcPhoneSettings)


def unregister():
    if core.state() not in (core.OFF, core.ENDED):
        core.load().dmc_phone_press(core.END)
    if bpy.app.timers.is_registered(step):
        bpy.app.timers.unregister(step)
    close()
    if Held.previews is not None:
        bpy.utils.previews.remove(Held.previews)
        Held.previews = None
    del bpy.types.Scene.dmc_phone
    for one in reversed(classes):
        bpy.utils.unregister_class(one)
