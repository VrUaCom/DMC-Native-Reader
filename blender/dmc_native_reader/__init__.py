"""DMC Native Reader in Blender. The core is the Reader's own (lib/); this only hands it Blender's things."""
from . import files, phone

bl_info = {
    "name": "DMC Native Reader",
    "author": "VrUaCom",
    "version": (2, 2, 0),
    "blender": (3, 6, 0),
    "location": "3D View > Sidebar > DMC; File > Import > DMC file",
    "description": "A phone in the hand as Blender's camera, and DMC files opened",
    "doc_url": "https://github.com/VrUaCom/DMC-Native-Reader",
    "category": "Camera",
}


def register():
    files.register()
    phone.register()


def unregister():
    phone.unregister()
    files.unregister()
