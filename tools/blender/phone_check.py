"""Run by Blender: the add-on of blender/ with a stand-in for the phone's Reader, over the network as the phone does it.

    blender [--background] --factory-startup --python tools/blender/phone_check.py -- <folder with dmc_native_reader> <robot.pac> <pictures' prefix>

With a window it looks at the pictures, too. "result: ok" at the end, or what failed.
"""
import base64, http.client, math, os, sys, threading, time, traceback, urllib.parse
import bpy

where, robot, prefix = sys.argv[sys.argv.index("--") + 1:][:3]
sys.path.insert(0, where)
import dmc_native_reader as addon
from dmc_native_reader import core, files, phone

failures, notes = [], {}
seen = not bpy.app.background


def check(what, right):
    print(("ok   " if right else "FAIL ") + what, flush=True)
    if not right:
        failures.append(what)


class Phone(threading.Thread):
    """Joins by the code's link, turns, walks, asks for pictures, presses the buttons."""
    def __init__(self, link):
        super().__init__(daemon=True)
        at = urllib.parse.urlsplit(link)
        self.host, self.key, self.done, self.pictures = at.netloc, at.path, False, []

    def ask(self, path, body):
        wire = http.client.HTTPConnection(self.host, timeout=10)
        try:
            wire.request("POST", path, body)
            return wire.getresponse().read()
        finally:
            wire.close()

    def until(self, what, seconds=30):
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            got = what()
            if got:
                return got
            time.sleep(0.03)
        return None

    def run(self):
        try:
            session = "/s/" + self.ask(self.key + "/join", "R1\n").decode()
            notes["joined"] = len(session) == 35
            said = self.until(lambda: next((line for line in self.ask(session, "R1\n").decode().split("\n") if line.startswith("C ")), None))
            pose = [float(v) for v in said.split()[4:]]
            notes["first"] = pose[:]
            count = int(said.split()[1])

            def put():
                nonlocal count
                count += 1
                return self.ask(session, "R1\nC %d 0 0 %s\n" % (count, " ".join("%.7g" % v for v in pose)))
            pose[0] += 100.0   # a metre along the scene's X
            pose[3] += 0.3
            put()
            time.sleep(0.5)
            notes["moved"] = pose[:]
            if seen:
                last = 0
                for _ in range(40):
                    got = self.until(lambda: next((g for g in [self.ask(session, "P1\n%d 960" % last)] if len(g) > 30), None))
                    if got is None:
                        break
                    last = int(got.split(b" ")[0])
                    self.pictures.append((time.monotonic(), got[got.index(b"\n") + 1:]))
                self.ask(session, "R1\nB f\n")
                got = self.until(lambda: next((g for g in [self.ask(session, "P1\nphoto 0")] if len(g) > 30), None))
                notes["photo"] = got[got.index(b"\n") + 1:] if got else None
                self.ask(session, "R1\nB v\n")
                # Until enough frames are recorded: a machine that draws slowly plays slowly, too.
                begun = time.monotonic()
                while time.monotonic() - begun < 1.2 or (len(phone.Held.take or ()) < 9 and time.monotonic() - begun < 40):
                    pose[2] += 5.0
                    put()
                    time.sleep(0.03)
                self.ask(session, "R1\nB v\n")
                time.sleep(1.0)
            notes["end"] = pose[:]
            self.ask(session, "R1\nend")
        except Exception:
            traceback.print_exc()
            failures.append("the phone's side stopped")
        self.done = True


def begin():
    drawing = phone.draw

    def timed(*arguments):
        begun = time.monotonic()
        try:
            return drawing(*arguments)
        finally:
            notes["drawn"] = notes.get("drawn", 0) + 1
            notes["longest"] = max(notes.get("longest", 0.0), time.monotonic() - begun)
    phone.draw = timed
    asked = phone.on_draw

    def counted():
        notes["calls"] = notes.get("calls", 0) + 1
        asked()
    phone.on_draw = counted
    addon.register()
    for thing in list(bpy.data.objects):
        bpy.data.objects.remove(thing, do_unlink=True)
    check("File > Import > DMC file", bpy.ops.dmc.import_file(filepath=robot) == {"FINISHED"})
    meshes = [thing for thing in bpy.data.objects if thing.type == "MESH"]
    check("the robot came: %d objects" % len(meshes), len(meshes) > 0)
    bpy.context.view_layer.update()
    corners = [thing.matrix_world @ v.co for thing in meshes for v in thing.data.vertices]
    middle = sum(corners[1:], corners[0].copy()) / len(corners)
    height = max(c.z for c in corners) - min(c.z for c in corners)
    camera = phone.camera_of(bpy.context.scene)
    camera.location = (middle.x, middle.y - 2.5 * height, middle.z)
    bpy.context.view_layer.update()
    check("Show a code", bpy.ops.dmc.phone(button=1) == {"FINISHED"} and core.state() == core.WAITING)
    check("the code is drawn", phone.Held.code is not None)
    link = core.taken(core.load().dmc_phone_link())
    check("in a local network", link.startswith("http://"))
    there = Phone(link)
    there.start()
    return there


def look(there):
    """A step of the check; True when it is over."""
    if core.state() == core.ASKING and "allowed" not in notes:
        notes["allowed"] = True
        bpy.ops.dmc.phone(button=core.ALLOW)
    if "moved" in notes and "place" not in notes:
        camera = bpy.context.scene.camera
        notes["place"] = camera.matrix_world.copy()
    return there.done and core.state() in (core.OFF, core.ENDED)


def finish(there):
    first, place = notes.get("first"), notes.get("place")
    check("joined and allowed", bool(notes.get("joined")) and "allowed" in notes)
    if first and place:
        # The scene's axes are the core's turned upright: X stays, its Z is Blender's -Y; centimetres there, metres here.
        check("the camera stands a metre aside", abs(place.translation.x - (first[0] / 100.0 + 1.0)) < 0.01 and abs(place.translation.y + first[2] / 100.0) < 0.01
              and abs(place.translation.z - first[1] / 100.0) < 0.01)
        ahead = -place.col[2].to_3d()
        yaw = notes["moved"][3]
        check("and looks where the phone does", abs(ahead.x - math.sin(yaw)) < 0.01 and abs(ahead.y + math.cos(yaw)) < 0.01)
    else:
        check("the camera moved", False)
    if seen:
        shots = there.pictures
        print("     drawn: %d, asked of the 3D view: %d, longest %.2f s" % (notes.get("drawn", 0), notes.get("calls", 0), notes.get("longest", 0.0)))
        # A machine that draws with its processor manages few of them.
        check("%d pictures" % len(shots), len(shots) >= (40 if sys.platform == "darwin" else 12) and all(jpeg[:2] == b"\xff\xd8" for _, jpeg in shots))
        if len(shots) > 1:
            print("     %.1f pictures a second, %d bytes each" % ((len(shots) - 1) / (shots[-1][0] - shots[0][0]), len(shots[-1][1])))
        for name, jpeg in (("view", shots[-1][1] if shots else None), ("photo", notes.get("photo"))):
            check("the " + name, bool(jpeg))
            if not jpeg:
                continue
            path = os.path.abspath("%s-%s.jpg" % (prefix, name))
            with open(path, "wb") as out:
                out.write(jpeg)
            if name == "view" and os.environ.get("PRINT_PICTURE"):
                print("picture:", base64.b64encode(jpeg).decode())
            image = bpy.data.images.load(path)
            values = list(image.pixels)
            shades = {round(values[i], 1) for i in range(0, len(values), 4 * 97)}
            check("the %s is %d x %d with %d shades" % (name, *image.size, len(shades)), len(shades) > 2)
        take = next((action for action in bpy.data.actions if action.name.startswith("DMC take") and "lens" not in action.name), None)
        check("a take is kept: %s" % (str(tuple(take.frame_range)) if take else "none"), take is not None and take.frame_range[1] - take.frame_range[0] > 5)
    addon.unregister()
    print("result: " + ("ok" if not failures else "FAILED: " + "; ".join(failures)), flush=True)


try:
    phone_there = begin()
except Exception:
    traceback.print_exc()
    print("result: FAILED at the start", flush=True)
    os._exit(1)
limit = time.monotonic() + 150
if not seen:
    while not look(phone_there) and time.monotonic() < limit:
        phone.step()
        time.sleep(0.01)
    finish(phone_there)
    os._exit(1 if failures else 0)


def watch():
    try:
        if not look(phone_there) and time.monotonic() < limit:
            return 0.02
        finish(phone_there)
    except Exception:
        traceback.print_exc()
        failures.append("the check stopped")
    sys.stdout.flush()
    os._exit(1 if failures else 0)


bpy.app.timers.register(watch, first_interval=0.5)
