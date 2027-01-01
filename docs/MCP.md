# The Reader for AI programs (MCP)

The command line tool of the Reader is also a server of the [Model Context Protocol](https://modelcontextprotocol.io): an AI program that
speaks it can look for the game's files, ask what they are, read their bytes and see them drawn.

It is **read only**: it opens files of the one folder you name and writes none there. It has no network of its own; the AI program starts it and
talks to it over standard input and output. What the AI program does with the answers is its own matter: they go to whatever model it uses.

## Setting it up

The command is `dmc_native_reader_cli mcp <game folder>`. The folder with `DMC3-0.nbz` will do: files inside the volumes are found too.

| System | Where the tool is |
| --- | --- |
| Windows | `dmc_native_reader_cli.exe` beside the program |
| macOS | `DMC Native Reader.app/Contents/MacOS/dmc_native_reader_cli` |
| Linux | `dmc_native_reader_cli`, in the package's `bin` |

Most programs take a JSON like this one:

```json
{
  "mcpServers": {
    "dmc-native-reader": {
      "command": "/Applications/DMC Native Reader.app/Contents/MacOS/dmc_native_reader_cli",
      "args": ["mcp", "/path/to/the/game/data/dmc3"]
    }
  }
}
```

## What it can be asked

| Tool | Answer |
| --- | --- |
| `find_files` | files by the words of their name |
| `open_file` | what the file is, the files inside it, its motions |
| `file_details` | everything the Reader knows of it, in pages |
| `file_bytes` | bytes, and what each of them is |
| `find_bytes` | where a place, bytes, a number or a text stands |
| `check_file` | the file check, with SHA-256 |
| `compare_files` | what differs between two archives |
| `picture` | the model, stage or texture drawn; a motion at a frame |
| `search_all` | bytes, a number or a text in every file of the game at once, and in which part of each file |
| `motion_frames` | up to 16 frames of a motion in one picture |
| `joints` | joints in numbers: place and turn, at one frame or several |
| `motion_events` | the actions that play a motion; effects and states by frames |
| `stage_data` | entrances, event zones, cameras, items, placed effects and enemy waves of a stage |
| `related_files` | what belongs with a file: archives beside it, parts inside it |

`inside` goes into an archive: `{"file": "pl000.pac", "inside": [2, 5]}` is file 5 of file 2 of Dante's archive.

`motion_events` does not list blows and sounds: their frames are in the game's code, not in its files. The effects come from what was noted of
the running classes ([how](research/dmc3-action-effects-v200.md)); one that is not listed may still exist.

`search_all` answers within about 20 seconds. In a whole game it may need several questions; each answer says where to go on.

Checked with a program of our own that sends the protocol's messages; not yet with other programs' clients.
