# Plugins

Plugins add content to the game without changing the program. Maps are the first type. A plugin holds data only: it
never contains code, and it never contains files from the game disc.

## Installing

Put plugins in the plugins folder and start the game. The default folder is `plugins/` in the port's user folder
(`~/Library/Application Support/Nightfire PC/plugins/` on macOS, `plugins\` beside the executable on Windows). The
launcher's **Plugins** row shows it and can choose another one (`[plugins] folder` in `nightfire.ini`; `--plugins <folder>`
on the command line).

A plugin is either of these, and both hold the same files:

- a **package**: a zip file named `<id>-<version>.nfplugin` (`.zip` also works), easy to send to someone;
- a **folder** with a `plugin.json`, easy to keep in git.

The game looks for them up to three folders deep, so the folder can be a checkout of a repository of plugins. It skips
names that start with `.` and folders named `dist` (build output), and does not look inside a plugin for others. If two
plugins have the same `id`, a folder wins over a package, then the first path in name order wins. The other is reported.

## Files

`plugin.json` is at the root of the folder or package. A package may instead have everything inside one top folder, which
is what zipping a folder in Finder or Explorer gives. Packages use the stored or deflate methods, without encryption or
zip64.

```json
{
  "format": 1,
  "type": "map",
  "id": "lisbon",
  "name": "Lisbon",
  "version": "1.0.0",
  "author": "Someone",
  "description": "One sentence for the menu.",
  "map": { "kit": 1, "data": "map.bin", "preview": "preview.png" }
}
```

| Field | Rule |
|---|---|
| `format` | the version of this specification: 1. A newer one is refused with a message |
| `type` | what the plugin adds. Unknown types are skipped and reported. The settings of a type are in the member with its name |
| `id` | 1 to 40 characters from `a-z`, `0-9` and `-`. It never changes: the game derives the map's level number from it |
| `name` | 1 to 31 bytes of UTF-8 |
| `version` | `major.minor.patch`, each from 0 to 999 |
| `author`, `description` | optional text, up to 200 bytes each |

Unknown members are ignored. File names in the manifest are relative, use `/`, and cannot contain `..`. Put the credits
and licences of the content in `credits.md`; the game does not read it.

## Maps (`"type": "map"`)

| Field | Rule |
|---|---|
| `map.kit` | the set of disc content the map builds on: 1 |
| `map.data` | the map data (below), up to 64 MiB |
| `map.preview` | optional menu picture: PNG, 8 bits per channel, not interlaced, up to 1024 x 1024. 310 x 210 is the original size |

**Kit 1** is the disc's `07000026` level: characters, weapons, animations and the sound bank, which every multiplayer level
shares, and these entities of its main map: 3 (spawn box), 34, 35 and 37 (barrel and debris), 40 (grapple point and weapon
box). The game takes them from the player's disc and replaces everything else in the main map with the plugin's data.

`map.data` is little-endian: eight `uint32` followed by six parts, one after the other, ending at the end of the file.

| Word | Contents |
|---|---|
| 0 | number of textures added |
| 1 | number of entities added |
| 2 to 7 | size in bytes of parts 0 to 5 |

| Part | Contents (block formats in [formats.md](formats.md)) |
|---|---|
| 0 | texture headers, appended to the payload of block `0x10` |
| 1 | palette headers, appended to block `0x0f` |
| 2 | texture and palette data blocks (`0x16`, `0x12`) |
| 3 | entity blocks (`0x2e`, `0x2d`, `0x04`) |
| 4 | bot navigation (`0x05`) and other blocks that follow the entities |
| 5 | the placement block (`0x1a`) |

Texture and entity indices continue after the kit's.

## Online matches

Every player needs the same map. The host sends the map's name, version and a hash of `map.data`. A guest without exactly
that data leaves the lobby with a message that says which map and version to install.

## Safety

The game checks the package, the manifest, the sizes and the block structure, and skips a plugin that fails with the
reason. The map blocks themselves then go through the original game's loader, which trusts its data. Only install maps from
people you trust.
