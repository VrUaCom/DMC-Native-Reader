"""Run by Blender on a folder the Reader wrote (the guide's robot, its first motion):

    blender --background --factory-startup --python tools/blender/check.py -- <folder> <picture.png>

Imports it with the Reader's own script, then looks at what Blender made of it: the counts of handoff.json, the
model's height in metres, that the motion moves it, that textures are there. Then a picture.
"""
import json, os, runpy, sys
import bpy

folder, picture = sys.argv[sys.argv.index("--") + 1:][:2]
runpy.run_path(os.path.join(folder, "open_in_blender.py"), run_name="__main__")
said = open(os.path.join(folder, "blender_result.txt"), encoding="utf-8").read().strip()
print(said)
notes = json.load(open(os.path.join(folder, "handoff.json"), encoding="utf-8"))
failures = []


def check(what, right):
    print(("ok   " if right else "FAIL ") + what)
    if not right:
        failures.append(what)


meshes = [o for o in bpy.data.objects if o.type == "MESH" and o.users_scene and not o.name.startswith("Icosphere")]
bones = sum(len(o.data.bones) for o in bpy.data.objects if o.type == "ARMATURE")
check("opened", said.startswith("ok: "))
check(f"{len(meshes)} objects of {notes['objects']}", len(meshes) == notes["objects"])
check(f"{sum(len(o.data.polygons) for o in meshes)} triangles of {notes['triangles']}", sum(len(o.data.polygons) for o in meshes) == notes["triangles"])
check(f"{bones} bones of {notes['joints']}", bones == notes["joints"])
images = [i for i in bpy.data.images if i.size[0] > 0 and i.type == "IMAGE"]
check(f"{len(images)} textures of {notes['textures']}", len(images) >= notes["textures"])
scene = bpy.context.scene
check(f"frames {scene.frame_start}..{scene.frame_end} at {scene.render.fps}", scene.frame_end == notes["frames"] - 1 and scene.render.fps == 60)


for o in bpy.data.objects:
    data = o.animation_data
    if data is not None:
        print("  ", o.type, o.name, "action:", data.action and data.action.name, "slot:", getattr(data, "action_slot", None),
              "tracks:", [(t.name, t.mute, len(t.strips)) for t in data.nla_tracks])
print("  actions:", [(a.name, tuple(a.frame_range)) for a in bpy.data.actions])


def places(frame):
    scene.frame_set(frame)
    graph = bpy.context.evaluated_depsgraph_get()
    out = []
    for o in meshes:
        seen = o.evaluated_get(graph)
        mesh = seen.to_mesh()
        out += [seen.matrix_world @ v.co for v in mesh.vertices]
        seen.to_mesh_clear()
    return out


for o in bpy.data.objects:
    if o.type == "ARMATURE":
        for frame in (0, scene.frame_end // 4):
            scene.frame_set(frame)
            print("  ", frame, [tuple(round(x, 3) for x in b.matrix.to_quaternion()) for b in list(o.pose.bones)[:5]])
for o in meshes:
    print("  ", o.name, "parent:", o.parent and (o.parent.type, o.parent.name, o.parent_type), "modifiers:",
          [(m.type, m.show_viewport, m.show_render, m.object and m.object.name) for m in o.modifiers],
          "groups:", len(o.vertex_groups), "weights:", [[(g.group, round(g.weight, 2)) for g in v.groups] for v in list(o.data.vertices)[:2]])
first, later = places(0), places(scene.frame_end // 4)
height = max(p.z for p in first) - min(p.z for p in first)
check(f"{height:.2f} m high, standing up", 0.5 < height < 4.0 and height > max(p.y for p in first) - min(p.y for p in first))
moved = max((a - b).length for a, b in zip(first, later))
check(f"the motion moves it by {moved:.3f} m", 0.01 < moved < 3.0)

scene.frame_set(scene.frame_end // 4)
centre = sum(p.x for p in later) / len(later), sum(p.y for p in later) / len(later), sum(p.z for p in later) / len(later)
camera = bpy.data.objects.new("camera", bpy.data.cameras.new("camera"))
scene.collection.objects.link(camera)
camera.location = (centre[0] + height * 0.9, centre[1] - height * 2.2, centre[2] + height * 0.3)
target = bpy.data.objects.new("target", None)
scene.collection.objects.link(target)
target.location = centre
track = camera.constraints.new("TRACK_TO")
track.target, track.track_axis, track.up_axis = target, "TRACK_NEGATIVE_Z", "UP_Y"
scene.camera = camera
sun = bpy.data.objects.new("sun", bpy.data.lights.new("sun", "SUN"))
sun.data.energy, sun.rotation_euler = 4.0, (0.9, 0.2, 0.6)
scene.collection.objects.link(sun)
scene.render.engine = "CYCLES"
scene.cycles.device, scene.cycles.samples = "CPU", 8
scene.render.resolution_x = scene.render.resolution_y = 480
scene.render.image_settings.file_format = "PNG"
scene.render.filepath = os.path.abspath(picture)
bpy.ops.render.render(write_still=True)
if os.environ.get("PRINT_PICTURE"):  # small, into the log
    import base64
    small = bpy.data.images.load(os.path.abspath(picture))
    small.scale(200, 200)
    small.filepath_raw, small.file_format = os.path.abspath(picture) + ".jpg", "JPEG"
    small.save()
    print("PICTURE " + base64.b64encode(open(small.filepath_raw, "rb").read()).decode())
sys.stdout.flush()
os._exit(1 if failures else 0)
