# Vents: size, textures, mouths, light and placement

Source: measured from the shipped maps, not from the wiki (`RiveE`, `AquaE` and `MuseD` in `stock/Packages/MapsEd` of https://github.com/OpenSCCT/scct-maps)

The wiki has no page on vents. This one gives the values three shipped 2v2 maps use.

How to read it:
- A **duct** is one straight box. A **route** is every duct a spy can cross without entering a room.
- A **mouth** is an opening into a room. Its **lip** is the bottom edge, measured from the floor of that room.
- **Texture scale** is texels per uu: the length of `TextureU` or `TextureV`. Below 1.0 the texture is stretched, above 1.0 it is squeezed.
- These are habits of three maps, not engine limits. Where a wiki rule exists, the rule wins.
- What a spy or merc can reach is read from the map data (sizes, ledge events, pipes, walkways). It was not tested in game.

| | RiveE | AquaE | MuseD |
|---|---|---|---|
| Routes | 10 | 20 | 18 |
| Mouths into rooms | 29 | 45 | 37 |

## Size

Interior space, width × height:

| Map | Overhead ducts | Ducts at floor level |
|---|---|---|
| RiveE | **128 × 160** | none |
| AquaE | **128 × 128** | **124 × 112** (one mouth 120 wide) |
| MuseD | **128 × 160**, a few 128 × 128 | none |

- Width is 128 almost everywhere: a few branches are 96-124. Height is what varies.
- A straight duct is about 300 uu long (median 288-336), at most 1984. Connected boxes add up to about 770-960, in L and U shapes of 2-6 boxes.
- Vertical drops and ceiling hatches are 128 × 128.
- The mouth has the same opening as the duct behind it. No mouth narrows.

Against the players (sizes measured in game for RE+):

| | Spy | Merc |
|---|---|---|
| Width | 70 | 70 |
| Standing height | 178 | 175 |
| Crouched height | 100 | **136** |

- No duct lets anyone stand.
- A 112 or 128 duct is too low even for a crouched merc. A 160 duct is not: there the lip height keeps mercs out.

## Texture scale

Ducts use a **128 × 128** metal texture, apart from some concrete ones in RiveE's spy spawn. The rule behind all three maps is **one repeat across each face**:

> scale = 128 / size of the face in uu

| Face | Size | Scale | Repeats across |
|---|---|---|---|
| Floor and ceiling | 128 wide | **1.0** | 1 |
| Wall | 160 high | **0.8** | 1 |
| Wall | 128 high | **1.0** | 1 |

Scale as built (along the duct × across the face), by share of the surface:

| Face | RiveE | AquaE | MuseD |
|---|---|---|---|
| Floor, ceiling | 1.0 × 1.0 (69%), 0.8 × 0.8 (9-13%) | 1.0 × 1.0 (100%) | 1.0 × 1.0 (97%) |
| Wall | 0.8 × 0.8 (50%), 1.0 × 0.8 (24%), 0.67 × 0.67 (9%) | 1.0 × 1.0 (98%) | 1.0 × 0.8 (85%), 1.0 × 0.67 (5%) |
| End cap | 0.8 × 0.8 (63%) | 1.0 × 1.0 (96%) | 1.0 × 0.8 (75%) |

- **Across** the face, the scale is fitted so the pattern ends at the corners. On about 90% of the wall surface the seam is within 1 texel of the duct floor.
- **Along** the duct, AquaE and MuseD use 1.0. RiveE uses 0.8 on half of its walls, which keeps the metal plates square, and fits some lengths (0.83-1.11) so the pattern ends with the duct.
- AquaE's 124 × 112 ducts keep 1.0 and cut the pattern off. They are short and dark.

Against the rooms (one repeat in uu, by share of the surface):

| | RiveE | AquaE | MuseD |
|---|---|---|---|
| Duct | **128** floor, **160** wall | **128** | **128** floor, **160** wall |
| Room floor | 256 (70%), 384 (27%) | 256 (43%), then 64-192 | 256 (81%), 512 (19%) |
| Room wall | 256 (45%), 384 (32%) | 256 (25%), then 96-384 | 256 (84%), 352 (14%) |

- Ducts and rooms have a similar texel density (0.67-1.0 in most places). The duct texture is half the size, so **its pattern repeats about twice as often as the room's**. That is what makes a duct read as small.
- Do not put a 256 or 512 room texture in a duct at room scale: only part of it shows on each face.

Materials:

| Map | Duct material | Type | Mouth trim |
|---|---|---|---|
| RiveE | `TXT_MAL.Conduit_Litspec` | `LitSpecularMaterial` | 12 frame meshes `STM_MALL.Mall.Mall_ConduitCadre`, 146 × 170 round a 128 × 160 mouth |
| AquaE | `Aquarium_TXT.Metal.aqua_metalventilref` | `Shader` | 27 frame meshes `Aquarium_STM.Ext.aqua_cadreventil`, scaled to fit |
| MuseD | `drpoc_chantier.BSP.moa_conduitventil` | `Shader` | A 32-64 deep collar textured `drpoc_chantier.BSP.moa_doortrim`, or a `chantier_poc.conduit` mesh |

- All three are dark grey (average colour about 24-38 of 255) with a metal reflection, so small lights show as streaks.
- The duct texture stops at the mouth. The trim separates it from the room wall.

## Mouth height

| How a spy uses the mouth | RiveE | AquaE | MuseD |
|---|---|---|---|
| Grabs the lip: it has its own ledge event | 22 | 18 | 22 |
| Walks in crouched: lip at floor level | 0 | 16 | 1 |
| Steps across from a walkway at lip height | 1 | 4 | 3 |
| From a pipe | 0 | 1 | 0 |
| Drops in through a floor hatch | 0 | 0 | 1 |
| **Out only**: ceiling hatch | 3 | 5 | 0 |
| **Out only**: raised lip with no ledge event, pipe or walkway | 2 | 1 | 10 |
| Blocked by a grille | 1 | 0 | 0 |

Lip heights of the mouths a spy can grab:

| Map | Usual lip | All lips |
|---|---|---|
| RiveE | **208-224** | 128, 160 ×2, 208 ×4, 224 ×9, 352 ×3, 384, 672, 1024 |
| AquaE | **160-224** | 128 ×2, 160 ×5, 176 ×2, 192 ×2, 224, 288, 296, 352, 416, 464, 712 |
| MuseD | **256** | 160, 224, 256 ×5, 288, 480, 560 ×3, 576, 608, 704, 816, 832, 1056, 1088, 1184, 1920, 2176 |

- 38 of these 62 lips are at 128-296: one standing grab, within the wiki's 208-320, or one obstacle climb below 208.
- Above 320, 18 of 24 lips have a lower ledge close by, so the spy climbs in stages. In RiveE the last pull is 224 in four of five cases: a 352 lip has a 128 prop in front, a 672 lip a 448 one.
- The ledge event runs along the lip itself, or 5 uu higher on the frame mesh.
- **Leaving the ledge event out is how the maps make a mouth one-way.** RiveE's two 384 lips over Parking Lifts have none; the 384 lip in Offices has one.
- Out-only lips are at 256-576, apart from one at 1664. Ceiling hatches are 320-896 above the floor.

Two things keep mercs out:
- a lip 128 or more above the floor, since ledges, pipes and hand-over-hand are for spies only;
- at floor level, a duct no more than 128 high.

The one exception is a 160 mouth at floor level on MuseD's exterior, next to where the spies start.

## Light

No vent zone sets ambient light. Everything visible in a duct comes from lights placed in it and from light spilling in at the mouth.

Lights placed inside ducts:

| | RiveE | AquaE | MuseD |
|---|---|---|---|
| Static lights | 46 | 23 | 29 |
| In-game (**G**) lights | 8, spy spawn only | 0 | 27, paired with the static ones |
| Duct length per static light | about 640 | about 1060 | about 560 |
| `LightBrightness`, usual | 30-40 | 30-40 | 80-100 |
| `LightRadius`, usual | 30-40 | 16-30 | 12 |
| Colour | hue 30-35 or 130-160 | mostly none | hue 140-150, saturation 200 |
| Connected ducts with no light | 1 of 23 | 10 of 22 | 4 of 21 |

- Lights sit at mid height, and half of them are within 180 uu of a mouth. They show the exits and leave long ducts dark in the middle.
- There are two styles: wide and weak (RiveE, AquaE), or tight and stronger pools (MuseD).
- AquaE's floor-level ducts have no lights at all.
- MuseD's **G** lights are brightness 200-255 and radius 10-20, with `bAffectOwnZoneOnly=True` and `bActorShadows=False`. They light the spy without leaking into the room.

Baked brightness of the floor (lightmap texels, 0-255; exteriors and sky left out):

| | RiveE duct | RiveE room | AquaE duct | AquaE room | MuseD duct | MuseD room |
|---|---|---|---|---|---|---|
| Median | 10 | 5 | 3 | 19 | 12 | 17 |
| Brightest 10% start at | 26 | 48 | 16 | 81 | 37 | 63 |
| Share below 5 (black) | 30% | 49% | 61% | 30% | 32% | 23% |

- A duct is not simply darker than the room. It is **flatter**: the bright end is a fifth to three fifths of the room's, and RiveE's ducts have a brighter median than its rooms.
- Aim for a duct floor around 3-12, with pools no brighter than about 40.
- Brightness falls away from the mouth: in RiveE the median is 14 in the first 128 uu, 10 up to 384, and 3 beyond.
- The colour is neutral to slightly cool.
- RiveE and AquaE raise the Xbox lightmap value in ducts to 256. MuseD keeps 32. Duct light has no fine detail to lose.

## Zone and sound

- RiveE and MuseD give most vents their own `ZoneInfo`, named after the place: `Offices Vent`, `Hi-Fi Back Vent`, `Café Vent`. AquaE mostly uses the name of the room next door.
- Their vent zones use the `EFFECT_Sewerpipe` reverb and a low rumble as the zone's `AmbientSound`.

## Placement and map control

| | RiveE | AquaE | MuseD |
|---|---|---|---|
| Routes that join two or more named areas | 8 of 10 | 13 of 20 | 12 of 18 |
| Named areas with a mouth (not spy spawns or vents) | 9 of 9 | 9 of 9 | 12 of 15 |
| Routes with an out-only or blocked end | 6 of 10 | 5 of 20 | 8 of 18 |
| Distance from an objective to the nearest mouth | 319-998, median 628 | 210-887, median 549 | 332-1455, median 805 |
| Lasers and cameras inside ducts | 0 | 0 | 0 |

How the maps use vents to balance control:
- **Everywhere, but never on top of the goal.** Nearly every area has a mouth, so mercs cannot seal a room by holding its doors. The nearest mouth to an objective is 200 uu away or more, and typically 550-800. The spy still has to cross the room.
- **Most routes have 2 or 3 mouths.** A spy seen going in can come out somewhere else, and one merc cannot watch every end.
- **Flanks inside one room.** The other routes start and end in the same area, usually at different heights.
- **Out-only ends.** More than a third of the routes have one. They are fast ways down into a room, and they do not give the spy a way back out.
- **Bypasses.** Four of AquaE's six 124 × 112 ducts have a mouth within about 155 uu of the trigger that opens a door. One goes round the hacked door to the flag in the Office. A spy who crawls through does not open the door.
- **Look, do not enter.** RiveE's vent into the merc spawn ends in a fixed grille (`Mall_grilleConduitSol`).

RiveE also gives each team a hold over the vents:
- **Spies must open three of them.** The Merc Spawn, Video Games and Hi-Fi Fan vents each cross a fan chamber with an active `SDamageVolume` (`HitPoints 100`, `bToggle True`).
  - Spies stop all the fans from one `Vent Fans` `SInterrupteur` in the Tech Room, with a 1 second hack. Mercs have their own switch to start them again.
  - The fans, their sound and the switches share one Tag (`Ventilo`).
  - An `SGamePlayObject` lamp at the duct ends swaps its mesh from `STM_MALL.Poc.led` to `STM_MALL.Poc.led_vert` (green), so a spy sees from outside whether the route is open.
- **Mercs see that a vent is in use.** Two `SVolumetricSensor`s have 17 `Volume`s fitted to the ducts and shafts, one sensor for the mall and one for the Hi-Fi store.
  - Each triggers its own `SAlarm` with no text, whose `Event` switches a section of the holographic map in the merc spawn.
  - Mercs learn that someone is in the ducts of that half of the map, not which duct.

## Recipe

1. Carve 128 wide × 160 high, or 128 × 128 to shut mercs out by size.
2. Use a 128 × 128 dark metal texture: 1.0 on floors and ceilings, 0.8 up a 160 wall. Start the pattern at the duct floor.
3. Frame each mouth with a mesh or a short trimmed collar.
4. Put the lip 208-256 above the floor, with a ledge event along it. For a higher lip, add a step so that the last pull is about 224.
5. Leave the ledge event out where the mouth should only be an exit.
6. Give each route 2-3 mouths in different areas, 550-800 uu from the objectives.
7. Place one weak light for about every 600 uu, near the mouths, and leave the middle dark.
8. Give the vent its own named zone with a portal at each mouth.
9. If vents make a map too strong for spies, gate a route or put a sensor in it, as RiveE does. Do not shrink the ducts.

## How the MCP tools apply this

- `blockout` `Vent` pieces default to **96 × 125**. Nearly every duct here is wider, and only AquaE's floor-level ones are lower. Pass `size` to match the shipped maps, such as `[128, 512, 160]`.
  - The layout check takes 125 as the crouch height, so a 112 duct gets a clearance warning. A crouched spy is 100 tall and fits. From 180 up it warns that a standing player fits.
- Pieces take one material, and `surfaces` changes a texture but not its scale. For a fitted wall, use `brushes` polygons with `textureU` and `textureV`.
  - For a 160 wall that faces X: `textureU [0, 1, 0]`, `textureV [0, 0, -0.8]`, `origin` on the duct floor.
  - With the default 96 × 125 piece, one repeat across is 1.33 on floors and 1.02 on walls.
- `geometric_events` `ges[{kind: "ledge"}]` adds the lip's ledge event.
- `environment` `lights` (preset `ceiling`) places the lights, and `zones[{locationName, spaces}]` names the vent. Set the zone's reverb and `AmbientSound` with `actors_edit`.
- `security` `devices kind:"motion"` builds an `SVolumetricSensor` with its `Volume`. `mechanisms` `buttons` builds the switch, and `environment` `volumes` the `SDamageVolume`.
- No `map_validate` rule checks these values. Report a difference as a suggestion, not as an error. The ledge events are checked against the wiki's heights.
- Rules: `ge.ledge-height`, `ge.ledge-reach`
