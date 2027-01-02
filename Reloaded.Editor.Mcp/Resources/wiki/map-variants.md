# Map variants: 2v2 and 3v3

Source: measured from the shipped maps, not from the wiki (`stock/Packages/Maps` and `MapsEd` in https://github.com/OpenSCCT/scct-maps)

The wiki does not say how a 2v2 map differs from a 3v3 map, or how large a finished map is. This page fills that gap. Each topic page has its own **Measured standards** section.

| Suffix | Version | Maps measured |
|---|---|---|
| `E` | 2v2 | 16: Aqua, Cine, Club, Fact, Krau, Miss, Moun, Muse, Orph, Pola, Rive, Sanc, Sche, Stat, Stee, Vert |
| `T` or `TC` | 3v3 | 7: Aqua, Club, Fact, Muse, Orph, Pola, Stee. No `TC` map was available |

How to read the counts:
- A value is listed as common when about two thirds or more of the maps that use the actor follow it, in both groups.
- Each `T` map is the same place as its `E` map, so the two counts are never added together.
- Sector maps are `OrphE`, `OrphT`, `MissE` and `StatE`. They are left out where a row says so.
- These are habits of the shipped maps, not engine limits. Where a wiki rule exists, the rule wins.

## Turning a 2v2 map into a 3v3 map

| What | In the 3v3 map | Maps |
|---|---|---|
| `PlayerStart` positions and teams | unchanged | 7/7 |
| `SDisk` positions | unchanged | 7/7 |
| `SCamNetwork` positions | unchanged | 7/7 |
| `SAmmoStock` and `SInfirmary` | unchanged | 6/7 (Club has one fewer of each) |
| Story `MinimumObjectives` | unchanged | 7/7 |
| `Duration` of the alarms that lock objectives | unchanged where the alarms are kept | 5/5 |
| Story objectives | **one more computer** (`SComputerObjectiveTrigger` with its own `SObjective`) | 5/7 (not Fact or Muse) |
| Detectors | **the same number or fewer, never more** | 7/7 (fewer in Fact, Muse, Orph and Pola) |

- Story objectives go from 5 to 6 in Aqua and Pola, and from 6 to 7 in Club and Stee. Orph goes from 3/3/3 per sector to 4/3/4, with one more flag as well.
- So 3v3 gives the spies more choice and no more security. It does not ask them for more objectives.

## Size of a finished map

| Count per map | 3v3 (T) range, median | 2v2 (E) range, median |
|---|---|---|
| `StaticMeshActor` | 364-1082, 722 | 362-1067, 646 |
| `ZoneInfo` | 9-53, 42 | 9-72, 44 |
| `BlockingVolume` | 5-81, 18 | 3-81, 11 |
| `AmbientSound` | 13-27, 23 | 8-57, 24 |

## Where the standards are

| Topic | Page |
|---|---|
| Starts per team, Deathmatch starts, distances | `spawn-points` |
| Objective counts, times, disks, `AtResetEvent`, `bChained` | `game-modes` |
| Alarm duration, detection delay | `alarms` |
| Hacking time | `buttons-and-hacking-panels` |
| Ammo, medkits, cameras | `level-ingredients` |
| Zone names and counts | `zones-and-volumes` |
| Static, in-game and Echelon light split | `lighting` |
| Strategic Map camera, `RecommendedNumPlayers` | `level-properties` |
| Tutorial path and tips | `map-tutorials` |
| File suffixes | `map-packaging` |
| Vents: size, texture scale, mouths, light, placement (three 2v2 maps) | `vents` |

## No common value

The maps differ too much to give a standard for these:
- size of `SPresenceTrigger`s, and mover times
- sound radius and volume
- fog, `LightBrightness` and `LightRadius`
- laser length, and camera patrol and constraints
- `DominationCaptureTime`
- number of detectors

Map Settings (lives, time limit, `RespawnTime`, `ScoreLimit`) were not measured: the map files do not hold them.

## How the MCP tools apply this

- `map_file action:"save_as"` with `mapName` always uses the `D` suffix. For a variant, pass `path` instead, such as `"AquaE"` or `"AquaT"`.
- To make a 3v3 map, save the 2v2 map under its `T` name first, then add the computer and its `SObjective` with `gameplay`.
- `map_query what:"summary"` gives the actor counts to compare with these tables.
- No `map_validate` rule checks these values. Report a difference as a suggestion, not as an error.
