# Plugins

Plugins add content to the game without changing the program: maps and weapon sets. A plugin holds data only: it
never contains code, and it never contains files from the game disc.

## Installing

Put plugins in the plugins folder and start the game. The default folder is `plugins/` in the port's user folder
(`~/Library/Application Support/Nightfire PC/plugins/` on macOS, `plugins\` beside the executable on Windows). The
launcher's **Plugins** row shows it and can choose another one (`[plugins] folder` in `nightfire.ini`; `--plugins <folder>`
on the command line).

A plugin is either of these, and both hold the same files:

- a **package**: a zip file named `<id>-<version>.nfplugin` (`.zip` also works), easy to send to someone;
- a **folder** with a `plugin.json`, easy to keep in git.

The game looks for them up to three folders deep (`a/b/c/plugin.json`), so the folder can be a checkout of a repository of plugins. It skips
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
| `version` | `major.minor.patch`, each from 0 to 999 without leading zeros |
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
| 0 | texture headers, 12 bytes for each texture, appended to the payload of block `0x10` |
| 1 | palette headers, 8 bytes for each texture, appended to block `0x0f` |
| 2 | texture and palette data blocks (`0x16`, `0x12`), one of each for each texture |
| 3 | entity blocks: any `0x2e`, one `0x2d` and one `0x04` for each entity, ending with the `0x04` |
| 4 | bot navigation (`0x05`; without it the map has no bots) and other blocks that follow the entities, but no end block (`0x1d`) |
| 5 | one placement block (`0x1a`) |

Texture and entity indices continue after the kit's.

The game reads part 4 when it starts. On a map with no path for bots, the menu locks **Bots**, a match against bots cannot be
chosen and Quick Game skips the map. Online, the default bot is left out and the lobby refuses bots.

## Weapon sets (`"type": "weapon-set"`)

A weapon set is only a `plugin.json`. It appears in **Player modifiers > Weapon set**, between Random and Custom, with its
name and description.

```json
{
  "format": 1,
  "type": "weapon-set",
  "id": "special-ops",
  "name": "Special Ops",
  "version": "1.0.0",
  "description": "State of the Art without the satchel charges and tripbombs.",
  "weapon-set": {
    "starting": "aims-20",
    "common": "sg5-commando",
    "standard": "phoenix-samurai",
    "specialist": "militek-mgl",
    "signature": "at-420-sentinel"
  }
}
```

All five slots are required, and a weapon can be in more than one. `starting` is what players and bots spawn with; the
others are the map's weapon places of that kind. The weapons are the ones the game's own Custom set offers:

| Kind | Names |
|---|---|
| Pistols | `wolfram-pp7`, `wolfram-p2k`, `kowloon-type-40`, `kowloon-type-80`, `raptor-magnum`, `raptor-magnum-50`, `delta-repeater`, `golden-gun` |
| Automatic weapons, shotgun | `storm-m32`, `deutsche-m9k`, `sg5-commando`, `sg5-commando-cloak-and-dagger` (the SG5 of the Cloak and Dagger preset), `aims-20`, `frinesi-auto-12` |
| Sniper rifles | `winter-tactical-sniper`, `winter-covert-sniper` |
| Launchers and lasers | `militek-mgl`, `at-420-sentinel`, `at-600-scorpion`, `phoenix-samurai`, `phoenix-ronin`* |
| Grenades and mines | `fragmentation-grenade`, `stun-grenade`*, `smoke-grenade`*, `remote-mine`, `laser-tripbomb`, `satchel-charge` |

\* Not in `starting`: bots cannot use it.

## Online matches

Only the host needs a weapon set: the host sends its five weapons with the rules of the match.

Every player needs the same map. The host sends the map's name, version and a hash of `map.data`. A guest without exactly
that data leaves the lobby with a message that says which map and version to install.

## Safety

The game checks the package, the manifest, the sizes and the block structure, and skips a plugin that fails with the
reason. The map blocks themselves then go through the original game's loader, which trusts its data. Only install maps from
people you trust.

## In the code

`data/plugin.h` reads packages, manifests and folders and knows nothing about maps. `data/plugin_map.h` holds the map
type: it checks the data, gives each map a level number (`0x07008000` to `0x0700ffff`, from the `id`) and builds its level
pack when the game opens `0700xxxx.bin`. Where the game chooses something by level, `ResetMap_DiscLevel` makes a plugin map
count as the kit's level. `net/arena_protocol.h` (`MapPlugin`) and `app/tcp_arena.cpp` compare the maps online.

`data/plugin_weapon_set.h` holds the weapon sets and the names of the weapons, which `nf_loader_check` compares with the disc.
In a match a plugin's set is a custom set (`kCustomPickupSet`) with the plugin's weapons; only the menu (`ui/arena_setup.cpp`)
tells them apart, and it leaves the player's saved Custom set alone.

A new type is a new module like these, which takes the plugins of its type from the `PluginScan`, and a name in `data/plugin.h`. Captures and
`--bench` ignore plugins unless `--plugins` or `--config` is given. `nf_loader_check <disc> <level> --plugins <folder>`
loads a plugin map with the original loader and checks it; the level number is in its first lines and in the game's log.
