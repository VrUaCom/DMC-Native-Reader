package com.dmcrengine.nativeviewer;

import java.io.File;
import java.util.function.Function;

/**
 * The private copies of the base rooms' archives: Android may take back the
 * access to a picked file, so what a room keeps is copied. Which room keeps
 * what is the core's (NativeBridge.baseRooms*); its handle here is
 * "copy file/name of the archive".
 */
final class RoomCopies {
    static final int ROOMS = 5;
    static final int ROOM = 0;
    static final int EFFECTS = 1;
    static final int CONFIG = 2;
    static final int SOUNDS = 3;
    /** The core's names of the parts, and the copies' names since the first version with one room. */
    private static final String[] PARTS = {"room", "effects", "config", "sounds"};
    private static final String[] FILES = {"room.bin", "room_effects.bin", "room_config.bin", "room_sounds.bin"};
    private static final String[] OLD_NAMES = {"room.name", "room.effects.name", "room.config.name", "room.sounds.name"};

    private RoomCopies() { }

    /** Room 1 keeps "room.bin", room 2 "room_p2.bin". */
    static String file(int room, int part) {
        return numbered(FILES[part], room, "_p");
    }

    private static String numbered(String name, int room, String mark) {
        return room == 1 ? name : "room" + mark + room + name.substring("room".length());
    }

    static String handle(int room, int part, String name) {
        return file(room, part) + "/" + name;
    }

    static String fileOf(String handle) {
        return handle.substring(0, Math.max(0, handle.indexOf('/')));
    }

    static String nameOf(String handle) {
        return handle.substring(handle.indexOf('/') + 1);
    }

    /** What versions before kept under names of their own, as the core's text. */
    static String oldText(Function<String, Object> prefs, File folder) {
        final StringBuilder text = new StringBuilder("chosen\t").append(number(prefs.apply("room.preset"), 1)).append('\n');
        for (int room = 1; room <= ROOMS; ++room) {
            for (int part = 0; part < PARTS.length; ++part) {
                final Object name = prefs.apply(numbered(OLD_NAMES[part], room, ".p"));
                if (!(name instanceof String) || !new File(folder, file(room, part)).isFile()) continue;
                text.append(room).append('\t').append(PARTS[part]).append('\t')
                        .append(handle(room, part, (String) name).replace("%", "%25").replace("\n", "%0A")).append('\n');
            }
            final int spawn = number(prefs.apply(numbered("room.spawn", room, ".p")), -1);
            if (spawn >= 0) text.append(room).append("\tspawn\t").append(spawn).append('\n');
        }
        return text.toString();
    }

    private static int number(Object value, int fallback) {
        return value instanceof Integer ? (Integer) value : fallback;
    }

    /** Deletes the copies that no room of `text` keeps any more. */
    @SuppressWarnings("ResultOfMethodCallIgnored")
    static void dropUnused(String text, File folder) {
        for (int room = 1; room <= ROOMS; ++room) {
            for (int part = 0; part < PARTS.length; ++part) {
                if (!text.contains("\t" + file(room, part) + "/")) new File(folder, file(room, part)).delete();
            }
        }
    }
}
