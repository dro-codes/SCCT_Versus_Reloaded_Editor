# Tool reference: fields and wiki defaults

The tool descriptions in `tools/list` give each argument's shape. This page gives the rest: what every field does, the wiki defaults the level-spec compiler applies, and what the checks look for. The conventions every spec tool shares (units, ids, positions, how intent tools merge) are in `scct://docs/tools`; every spec field is in `scct://schema/level-spec`; every rule is in `scct://rules`.

## level_build

The compiler turns a `scct.level-spec` into one `mcp.plan` that the editor runs as ONE Undo step: blockout pieces as Map Design pieces, every actor through one Map JSON document, objective player counts, GEs, Level Properties, the Map Design records and the stored spec. It then builds the geometry, runs Map Check and takes a top-view screenshot. If a step inside that Undo step fails, every map change of the plan is rolled back; a failure after it (the build, Map Check, a save, or a dialog after a file was written) keeps the map changes and says so with `rolledBack: false`.

- `spec` or `path`: as `level_spec_validate` (a `.level.json` on this machine, or `scct://examples/<name>`).
- `mode`: `preview` (the default; `dryRun: true` too) asks the editor for its preview rows (what each create, update and delete would do) and returns the plan PNG, changing nothing. Without an editor it is the offline compile. `apply` builds it; errors in the spec block apply unless `force: true`. When a preview has errors or findings about other parts of the spec, the spec it built is saved in the work folder (`specFile`) and `next` points `level_spec_validate` at it.
- `sync`: the map stores the spec it was built from, with the ids' actors and brushes (the sidecar; `map_query what:"spec"`).
  - `incremental` (the default when there is one) builds only the difference by id: new ids are created, changed pieces rebuilt, changed actors updated (or recreated when their class, team or Tag changes), ids the spec dropped deleted, the rest left alone.
  - `replace` (the default otherwise) deletes everything the last build made and builds the spec afresh.
  - `merge` lays the given spec over the stored one first, so a fragment adds to the level.
- `brushMode`: `pieces` (the default; Map Design pieces the panel can keep editing) or `polygons` (plain polygon brushes, for per-face textures).
- `build`: `geometry` (the default: the Map Design geometry build, then Map Check), `all` (the full build with lighting; minutes), `none` (no build, no Map Check).
- `screenshot` (default true): the top view after the build, returned as an image. `save`: `map.save` to this path after the build (`Packages\MapsEd`, ASCII, a stem without spaces: the first four letters of the map name plus D, such as `AquaD.sdc`; `scct://wiki/map-packaging`).
- With Require approval on, the editor shows the change for the user to approve; `approval_wait` follows a long wait.

It returns `created`, `changed` and `removed` by spec id (with the actor path the editor gave each), `validation` (the compiler's and the rules' findings with JSON pointers and wiki pages), `mapCheck`, `mapSettings` (written into `<Map>-i.MapSettings` before the save, with what they replaced; when the editor refuses them, why, the checklist and the manual steps), the step results, `undo` (`editor_undo` with that call reverts the whole build) and `next`: a new map is saved (`map_file save_as`), the editor restarted (`editor_restart`) and only then given Map Settings (`map_settings`), as `scct://wiki/map-settings` requires.

The wiki defaults the compiler applies:
- PlayerStart `TeamNumber` 0 spy / 1 merc, 4 per team at floor+48 (spawn-points).
- SMission `GM_Multi` with objectives and triggers by exact name; terminals at floor+78 using `DominationCaptureTime`; SFlag with 1-5 drop zones; sector missions chained (game-modes).
- SDisk groups cycling 1/2/3; deathmatch `AtResetEvent` switching security off.
- Detectors' `Event` set to their SAlarm's `Tag` (alarms); a closed CamNet loop with one `bFirstCam` (level-ingredients).
- Doors `TriggerOpenTimed` with `ME_WaitAndRetryWhenEncroach` (movers); SInterrupteur interaction 120/60 (buttons-and-hacking-panels).
- Static lights `LE_None`, `LE_Spotlight` or `LE_Sunlight` only (lighting).
- A ZoneInfo with `LocationName` per zone and portals where zones meet (zones-and-volumes).
- `GE ADD` for each geometric event, pipes and ladders low end first (geometric-events).

## blockout

Lays out the level's spaces as Map Design pieces, the RE+ blockout the Map Design panel can keep editing (`scct://docs/map-design`): rooms, corridors, vents, crawlways, doorways, stairs, ramps and platforms, plus polygon brushes, per-face textures and static meshes.

- `pieces [{id, kind: Room|Corridor|Vent|Crawlway|Doorway|Platform|Stairs|Stairs L|Stairs U|Spiral|Ramp, size: [width (local X), length (local Y), height], at: [x, y] (the centre; z from storey), storey, yaw (multiples of 90 keep walls on the compass), name, material (Package.Group.Name), construction, thickness, ceiling, portal, attach: {to, side: north|south|east|west, offset} (flush against another piece's wall, running away from it), steps}]`. The world is solid: rooms are carved out of it (construction Carve, walls `defaults.thickness`, 16), corridors cut through the walls they join, vents are crouch height (125) and crawlways 105. Additive stairs, ramps and platforms belong inside carved space.
- `doorways [{id, between: [a, b] | host + side + offset, size: [width, height], sill, depth, portal, name}]`: openings cut from a wall's inside face; `portal` puts a zone portal in it (default true, or only where two zones meet when zones are given). 96 x 128 fits a standing player (180 tall).
- `storeys [{id, z, name}]` and `vertical [{kind: stairs|lift, from: storeyId, to, at: {in, u, v}, shape, width}]` join floors.
- `brushes [{id, csg: CSG_Add|CSG_Subtract, polyFlags, class, at, polygons: [{vertices: [[x, y, z]...], texture}]}]`: polygon brushes.
- `surfaces [{brush, faces: [floor|ceiling|+X|-X|+Y|-Y], texture}]` texture a piece's faces after the build. A face is named by where its surface normal points, so a carved room's east wall is `-X`; both brush modes texture the same wall.
- `meshes [{id, mesh: StaticMesh'Pkg.Group.Name', at, yaw, scale, fit: floor}]` place StaticMeshActors.
- `defaults {construction, thickness, material, lights: rooms (a ceiling light in each room) | none, startsPerTeam}`.

The Map Design checks run on the result (`validation`): steps at most 35 high, slopes at most 45 degrees, standing clearance 96 x 180, crouch 125, rooms reachable through doorways. The geometry is rebuilt afterwards. Spawns, objectives and the rest go in through gameplay, security, mechanisms, events and environment, which place things `{in: pieceId}`.

## gameplay

Who spawns where and what each mode plays (`scct://wiki/spawn-points`, `scct://wiki/game-modes`).

- `spawns {spy, merc: {in: roomId | [roomIds], count (default defaults.startsPerTeam, 4), facing: {toward: id | position}, spacing} | [{id, at, yaw | facing}], toggles: [{id, team: spy|merc, in | at, enabledBy (an event Tag)}]}`: PlayerStarts with `TeamNumber` 0 (spy) and 1 (merc) on a 128-unit lattice at floor+48; the wiki wants at least 3 per team (an error in release). `toggles` are STriggerPlayerStarts whose Tag is the toggling event.
- `modes [story, diskhunt, deathmatch]` add to the modes the level plays (giving a mode's section adds it too); `removeModes` drops modes together with their sections.
- `story {mission, objectives, sectors}`:
  - `mission {id, name, description (the Spy text), descriptionDef (the Merc text), minimumObjectives, chained, atResetEvent}`: an SMission with GameMode `GM_Multi` listing its SObjectives by exact name.
  - `objectives [{id, name, description, descriptionDef, visibilityZone (a zone id), at, triggers [...]}]`: each SObjective lists its Triggers.
  - `triggers [{id, kind: terminal|flag|bomb, at, triggerName, ...}]`: a terminal is an SComputerObjectiveTrigger at floor+78 using `dominationCaptureTime` (CaptureTime on a terminal warns); a flag is an SFlag with `resetTime` and 1-5 `dropZones`; a bomb target an SBombTargetObjectiveTrigger with `captureTime`.
  - `dropZones [{id, at} | {ref: id}]`: `{id, at}` makes an SFlagDropZone; `{ref}` names one another flag's entry made, so flags share drop zones as the wiki allows.
  - `sectors [{id, name, brief, briefDefend, objectives [ids], required, actions [{kind: open|light|sound|announce|trigger, target, delay (0 to 86400 seconds), ...}]}]`: sectors chain under a `GM_Multi` mission with `bChained True`, each sector mission `GM_Undefined` with `bChained False`, with `Zone<N>_Complete` SMagicEvents and `Zone<N>_Announce` SAlarms. An `open` action on a door that has its own presence or button trigger is an error with `hold`: give the door `trigger {kind: "event"}` or the action `hold: false`.
- `diskhunt {disks: {in: [roomIds], count} | [{id, at, group}], resetTime, mission}`: an SMission `GM_DiskHunt` listing every SDisk, `Group` cycling 1/2/3, disks kept clear of geometry; the Map Settings ScoreLimit (`map_settings`) must not exceed the disks placed.
- `deathmatch {disableSecurity, mission}`: an SMission `GM_DeathMatch` whose `AtResetEvent` fires an SMagicEvent that switches the security off.
- `playerCounts [{objective, min, max, open}]` (matched by objective) and `targets {mission, sizes: [8 counts, 1v1 to 8v8]}`: objective player limits.

Placement is checked too: spy starts not within 512 units of an objective, the teams not within 768 of each other, every objective within 4096 of a merc start, objectives reachable from the spawns.

## security

Alarms, detectors and the camera network (`scct://wiki/alarms`, `scct://wiki/level-ingredients`).

- `alarms [{id, name, description (the Merc HUD text), descriptionSpy, duration, priority 0-5 (5 when it locks something, 2-4 otherwise), outputs [ids or Tags it triggers: doors, lights, events], lockMovers [{mover: a door id, action}], lockObjectives [objective trigger ids], at}]`: SAlarms. `outputs` fill Events, `lockMovers` the complete MoversToLock structs (ActionBeforeLock default `ActionBeforeLock_None`), `lockObjectives` ObjectiveTriggersToLock; a bomb target (SBombTargetObjectiveTrigger) is never locked.
- `devices [{id, kind: laser|camera|motion|presence|mine, at | in | box, facing, alarm (an alarm id), detected: spy|merc|both, length, radius, height, coneAngle, maxDistance, patrolAngle, rotationVelocity, detectionDelay, hideLaser, spawnPercent, props}]`: each detector's Event is its alarm's Tag; `detected` sets DetectedClass (SPawnAttaque, SPawnDefense, SBasePawn). A motion sensor is an SVolumetricSensor plus its detection Volume, a polygon brush sized to `box` (`{min, max}` or `{in: roomId, height}`). Lasers and presence detectors sit 48 units above the floor, cameras at 200.
- `camnet [{id, camName, at, yaw | facing, first, constraints {pitch: [min, max], yaw: [min, max]}}]`: SCamNetwork cameras wired NextCam/PrevCam as one closed loop in list order (new cameras join the end of the loop), exactly one `bFirstCam` (`first`, else the first listed), `bBlockActors` and `bBlockPlayers` True. A Versus map needs at least one, or the Mercs softlock.

Checked: detectors wired to an alarm, alarms fed and doing something, motion sensors with a volume, MessagePriority 0-5, no SAlarmZoneInfo (RE+ never makes one), the CamNet loop. Doors to lock come from mechanisms.

## mechanisms

Doors, movers, elevators, buttons and hacking panels (`scct://wiki/movers`, `scct://wiki/elevators`, `scct://wiki/buttons-and-hacking-panels`).

- `doors [{id, mesh: StaticMesh'Pkg.Group.Name', at: {doorway: id} | position, yaw, open: {offset: [x, y, z]} | {yaw: degrees}, moveTime, stayOpen, trigger: {kind: button|panel|presence|event, hackTime, usableBy: spy|merc|both, at, radius, text}}]`: static-mesh Movers, `Key 0` closed and `Key 1` open (KeyPos/KeyRot), NumKeys 2, InitialState `TriggerOpenTimed`, MoverEncroachType `ME_WaitAndRetryWhenEncroach`, left at Key 0. A presence trigger is an SPresenceTrigger whose Event is the door's Tag; button and panel make an SInterrupteur; event leaves it to a Tag.
- `movers [{id, class, mesh, at, yaw, keys [{offset, yaw, pitch, roll}], moveTime, stayOpen, initialState, encroach}]`: other static-mesh movers (brush movers are not supported).
- `lifts [{id, shaft: pieceId, storeys: [storeyIds], start, mesh, moveTime, doorMesh, carDoorMesh, doorOpen, doorMoveTime, doors, switches, carSwitch}]` (`scct://wiki/elevators` has the whole of it):
  - With a `mesh`, an SLift with one key per storey (the `start` storey first, `KeyNum` 0); `MoveTime` defaults to about rise / 160, 1.5-8 s. Without a mesh, a two-storey lift is the Map Design brush platform (192 x 192), which has no doors.
  - A storey's opening onto the shaft is the spec doorway joining the shaft whose sill is within 128 units above that storey's floor, or its `doors [{storey, doorway | at, yaw, mesh}]` entry.
  - With `doorMesh`, each opening gets an external door: an `Engine.Mover` with `Key 0` = open and `Key 1` = closed, `KeyNum` 0 on the start storey and 1 on the others, InitialState `TriggerControl`. `doorOpen` is how it opens from closed (`{offset}` or `{yaw}`; by default it rises by its height), `doorMoveTime` defaults to 1 s. The car gets an SLiftDoor (mesh `carDoorMesh`, default `doorMesh`), listed in the lift's `LiftDoors`. Without `doorMesh` the lift has no doors (warning `elevator.doors`).
  - Unless `switches: false`, a TriggerToggle call switch beside each storey's opening and, unless `carSwitch: false`, one in the car that rides with it. `DoorsAndSwitches` has one entry per storey: that storey's door, the car switch and the other storeys' call switches.
  - Never model lift doors with `doors`: those are TriggerOpenTimed with their own presence trigger, open whenever someone comes near, even with the car on another floor, and the SLift does not control them.
- `buttons [{id, kind: button|panel, at, yaw | facing, targets: [ids or Tags], hackTime, usableBy, text, mesh}]`: an SInterrupteur with fInteractionHeight 120, fInteractionRadius 60, bInteractInFront, UseRelativeLocation 55,0,0 (button) or 39.5,3,0 (panel) and UseRelativeRotation yaw 32768; its Event is the target's Tag, several targets fan out through an SMagicEvent; `usableBy` spy U_SPAWNOFFENSE, merc U_SPAWNDEFENSE, both U_BOTH (a merc panel with a hack time warns: the wiki calls it unsupported).

Alarms lock doors with security `alarms[].lockMovers`.

## events

Wiring between things, and timed and scripted events (`scct://wiki/events`, `scct://wiki/level-properties`).

- `links [{from, to, delay, untrigger}]` (matched by from and to): from's Event becomes to's Tag; a delay (0 to 86400 seconds, as an SMagicEvent takes it) goes through an SMagicEvent action.
- `magic [{id, document, at}]`: SMagicEvents from `scct.smagic-event` documents (`scct://schema/smagic-event`, the SMagicEvent Workbench format).
- `messages [{id, spy, merc, time, priority, at}]`: SMessageTriggers, HUD text per team.
- `shakers` and `noises [{id, class, at, properties}]`: SShaker and SNotifyNoise.
- `level [{event, sendAtTime}]` (matched by event): events the LevelInfo sends at a time counted back from the end of the match; use a negative time, since 0 or more never fires. The LevelInfo has one `Event` and one `SendAtTime` (whole seconds); several level events go out through one SMagicEvent, `LevelEvents`, that the LevelInfo sends at the earliest time and that delays each of the others by how much later it is due. So they all hang on the earliest: in a match shorter than the earliest `|sendAtTime|` none of them fires. One due more than 86400 seconds after the earliest is an error at its `sendAtTime` (an SMagicEvent delays a day at most).
- `triggerLights [{light (an environment light id), object (an SGamePlayObject id), initiallyOn}]` (matched by light): the light becomes an STriggerLight in the object's ObjectLights.

Ids are Tags, so links stay consistent; `map_query what:"wiring"` lists the live links and the unresolved ones.

## environment

Lights, sound, zones, volumes and what dresses a level (`scct://wiki/lighting`, `sound-actors`, `zones-and-volumes`, `level-ingredients`, `gameplay-objects`, `vision-mode-properties`, `static-meshes`, `fish`, `softbody-actors`, `animated-meshes`, `map-tutorials`).

- `lights [{id, preset: ceiling (LE_None) | spot (LE_Spotlight; cone sets LightCone, else the class default) | sun (LE_Sunlight; needs a Fake Backdrop in the zone) | echelon-spot (LE_ESpotShadow, EchelonNormalInfluence 0.9), in | at, radius, brightness, hue, saturation (0-255), cone, corona, switchable (an STriggerLight events can switch), yaw, pitch}]`. Static lights only use LE_None, LE_Spotlight or LE_Sunlight; they bake with `map_build what:"all"`.
- `sounds [{id, class (SoundTrigger, MusicTrigger, SAmbientSoundTrigger, AmbientSound), sound: Sound'Pkg.Group.Name' (already loaded), at, radius, volume 0-255}]`.
- `zones [{id, locationName, spaces: [pieceIds], portals}]`: a ZoneInfo with LocationName in each zone and zone portals in the doorways where zones meet; put every spawn room in a zone.
- `volumes [{id, class: Volume|SDamageVolume|ERainVolume|BlockingVolume, box: {min, max} | {in, height}, locationName, priority}]`: polygon brushes sized to the box.
- `ingredients [{id, kind: ammo (SAmmoStock, interaction 60 high / 120 radius) | infirmary (SInfirmary, blocking, 120 / 60) | glass (SVitre) | extinguisher | projector | sprinkler (hidden) | puddle | balltrap, in | at, yaw}]`.
- `objects [{id, mesh, at, yaw, damageable, hitPoints}]`: SGamePlayObjects, never bPickable. `meshes [{id, mesh, at, yaw, scale, fit: floor}]`: StaticMeshActors.
- `vision [{target, heatIntensity, heatOpacity, heatRadius, emfIntensity, emfOpacity (0-1), properties}]` (matched by target): thermal and EMF vision values on a spec or existing actor.
- `props`, `fish` (SFish: bPilote on the leader, Pilot on followers), `softbody`, `animated` (SAnimatedMesh) and `tutorials` (SZoneTips, SHelpPath, SEndZoneTip): `[{id, class, mesh, at, yaw, scale, properties}]` with raw property values (leaves are strings, structs objects, `{"$ref": id}` for actors).
- `softbody`: the classes are in the SoftBody package: ESBPatchActor (the usual cloth, the default), ESBStripDoorActor (the wiki writes ESBStripeDoorActor), ESBRopeActor and ESBChainActor; a short name gets `SoftBody.`. Only ESBChainActor takes a `mesh` (its LinkMesh); a patch draws its cloth with the texture in `properties.Texture`. Never copy a SoftBody actor: make each one new.

Zones and volumes change brushes, so the geometry is rebuilt (build auto).

## geometric_events

Geometric events, the ledges, pipes and wires players climb (`scct://wiki/geometric-events`).

- `ges [{id, kind: ledge|hoh|pipe|ladder|zipline|fence|pole, points}]`: each runs the editor's GE ADD (ledge LG, hoh HOH, pipe PIPE, ladder LADDER, zipline ZL, fence FENCE, pole POLE). Two points along the edge for ledge, hoh, zipline, fence and pole; three for pipe and ladder: bottom, top, then the side the player climbs from. Pipes and ladders are put low end first with the side point at that height, as the game needs. New GEs are added to the spec's list (one with an id updates that GE). Neither this tool nor `level_build` ever deletes a GE: one taken out of the spec stays in the map (an `incremental.ge` warning says so). See [Deleting a GE](#deleting-a-ge).
- `geTriggers [{id, toggle, geMask, at}]`: SGETriggers that switch GE groups; the starting mask is `map_settings level.geActivationMask`. GE IDs are set by hand in the editor (Set GE ID).

The wiki's measurements are checked (`validation`): ledge grab 208-320 standing, 448 running, 512 co-op, obstacles 115, pull-up 64, a ledge at least 32 long; fences 88-128 high (96 best) with a bClimbable texture; hand-over-hand 216 clearance; ladders an even number of bars, at least 8 (32 units a bar); ziplines at most 384 up with 198 clearance; pipes and ladders from the low end. `map_validate` measures them again on the built map.

Called with no `ges`, `geTriggers` or `remove`, it only lists the GEs: `listed`, every GE in the map as `map_query what:"ges"` reads it (below), and `spec`, the stored spec's, each with `inMap` (the `index` of the live GE it matches, or false when the map has none). After a change the result has `geList` (the first 200 live GEs) too.

## Reading the map's GEs

The editor keeps no list of its geometric events that RE+ can read, so the bridge op `ge.scan` has the editor write a MAP EXPORT to a temporary file (deleted afterwards) and reads its `Begin GE` blocks a line at a time: every GE of the map, stock and placed by hand. The export is the cost (seconds on a large map; `timing.exportMs` says how long it took), so read once and reuse the result.

- `map_query what:"ges"` takes `box {min, max}` (a GE with a point inside, or its line through it), `kinds` (LG, HOH, PIPE, LADDER, ZL, FENCE, POLE, or ledge, hoh, pipe, ladder, zipline, fence, pole) and `limit` (default 500, at most 5000). It returns `ges [{index, kind, points, hash, raw, params?, design?}]`, `total` (every GE in the map), `matched` (after box and kinds), `returned`, `truncated` and `counts` by kind. `index` is the GE's place in the export: adding or deleting a GE moves the ones after it, so it is not an ID. `hash` (the kind and the points to a thousandth of a unit) names the same GE in every read. `points` are as the export has them, `[[x, y, z], ...]`, what `geometric_events` takes. A GE that Map Design placed carries `design {kind, members}` (its record and marker brushes); with no box or kinds, `designRecords.missing` lists records whose GE is no longer in the map.
- An editor older than `ge.scan` answers with Map Design's records only (`source: "ge.list"`, `partial: true`).
- `map_validate` measures every GE `ge.scan` finds (stock ones too) with the `ge.*` rules; `sources.ges` says how many and which kinds it could not measure.
- `plan_render` of the live map draws every GE as a purple line (`ges.drawn`).
- `view_screenshot overlay:["ges"]` draws every GE onto the screenshot: its line in the kind's colour (ledge yellow, hoh orange, pipe cyan, ladder green, zipline magenta, fence red, pole blue; a pipe's or ladder's foot joined to its side point) with a label `<kind> <index>`. The editor reports the camera it shot from (`camera {location, rotation, mode, FovAngle, OrthoZoom}`, also in the result), and the points are projected as the viewport draws them: perspective with FovAngle across the width, or the top view (mode 13) OrthoZoom / 15 units across. `overlay` gives `drawn`, `offscreen` and `total`; `overlayError` says why nothing was drawn (an editor that reports no camera, for one).

### Deleting a GE

No tool deletes a GE by itself. The bridge op `ge.delete` runs the editor's GE DELETE, which deletes whatever GEs the user has selected in the editor (GE mode): it takes no target, and the bridge can neither select a GE nor see which is selected. To delete one:

1. Find it with `map_query what:"ges"` (and `view_screenshot overlay:["ges"]` to show the user where it is) and keep that result.
2. Ask the user to select exactly that GE in GE mode, and wait until they say it is selected.
3. Run `workflow_request` with `op: "ge.delete"`.
4. Read `map_query what:"ges"` again and compare by `hash`: report which GEs went, and if it was not the one intended, say so.

Whether the editor's Undo brings a deleted or added GE back is not confirmed yet.

## map_settings

Level Properties, Map Settings, interface textures and the in-game minimap (`scct://wiki/level-properties`, `scct://wiki/map-settings`).

- `level {song, deathPawnHeight (fDeathPawnHeight: below everything players use, or 0 for off), motionTracking: standard (MTVOffset 52, MTVSlope 85) | enhanced (8/8), events [{event, sendAtTime (negative: seconds before the end)}] (replaces the list; several chain off the earliest through one SMagicEvent, as under events), geActivationMask (the starting GE mask)}`: the LevelInfo, written with `settings.edit` inside the Undo step. The properties are written by their own names (`Song`, `fDeathPawnHeight`, `Event`, `SendAtTime`, `MTVOffset`, `MTVSlope`, `GEActivationMask`); the Level Properties sheet's headings (Events, MotionTrackingTweak, MapSnapshotInfo) are only categories.
- Map Settings (SMapSettings): `mapName` (in capitals), `briefSpy` and `briefMerc` (shared by every mode), `legend` (date, place and a one-line story; `|` breaks lines), `legendInBrief` (the numbered minimap zones), `modes [{mode: story|diskhunt|deathmatch, respawn 5-15, timeLimit 0-20 minutes, spiesLives and sentriesLives 0-10 (0 is unlimited), scoreLimit, handicap, numDisksMax (Disk Hunt; at most the disks placed), strings {explicationSpy, explicationMerc, briefSpy, briefMerc, legendSpy, legendMerc}}]` matched by mode (`removeModes` drops one); or all of it as one object in `mapSettings` (also called `settings`). Modes[] and ModesStrings[] are written index-aligned with GameModeId GM_Multi, GM_DiskHunt or GM_DeathMatch, and LegendModeInBrief* defaults to the Ubisoft text.
  - SMapSettings exist only once a new map is saved, closed and opened again: `map_file action save_as`, `editor_restart`, then this tool. The editor finds them at `<Map>-i.MapSettings` (after loading `<Map>-i` as File > Open does), checks the values against their schema and writes them (`mapsettings.set`); the map save keeps them. A `Modes` entry gets the fields its mode names, and the editor keeps the entry's other fields (or their defaults for a new entry). The result's `mapSettings` has `applied`, the `values` and `checklist`, and `result` {before, after, filled, revert}: Undo may not reach them, so `revert` is the `mapsettings.set` call that puts them back. When the editor refuses (`unsaved_map`: no file yet; `no_map_settings`: none in `<Map>-i` until the saved map is reopened, or the user opens Map Settings once), it says `applied: false` with the reason, the checklist of values and the manual steps (right-click empty viewport space > Map Settings), and the values stay in the spec for the next try. `map_query what:"mapsettings"` reads them with their schema (`includeSchema`).
- `interface {menu, briefing (256 x 256, DXT5 with alpha), loadingAtt, loadingDef (512 x 512, DXT1)}`: image files on this machine (full paths, or relative to the work directory) imported into the map's `<Map>-i` package (`interface.texture`; PNG, BMP, JPEG, GIF and TIFF are resized, TGA must already be the right size; `image_convert` prepares them).
- `minimap true` or `{floors: [z...], framing: gameplay|everything|current, style, objectives, spawns, meshes, briefing, briefingFloor}`: draws the in-game (F7) map from the built geometry into the LevelInfo's `MapFloors` and `SnapshotCamera` (the MapSnapshotInfo category of Level Properties; `minimap.apply`).

Checked: MapName in capitals, the ranges above, one Modes and ModesStrings entry per mode, Disk Hunt ScoreLimit and Handicap against the disks, SendAtTime negative, interface texture formats. Save the map afterwards (`map_file action save`).

## Brush vertices (map_query brush, actors_edit move_vertices)

`map_query what:"brush"` reads one brush's polygons and the `actors_edit` action `move_vertices` moves its vertices, with nothing selected in the editor (the bridge ops `brush.polygons` and `brush.setvertices`, `scct://docs/ops`).

- `map_query {what: "brush", name, space, limit}`: `name` is the brush's path (`MyLevel.Brush3`), object name or `{path, class}` (`actor` works too). `space` is `world` (the default: as the viewports show the brush) or `local` (relative to its Location, as the brush stores its polygons and as a Map JSON `polygons` brush takes them). It returns `csg` (`add`, `subtract`; `active` for the builder brush), `location`, `rotation`, `locked`, `closed`, `convex`, `polygonCount`, `vertexCount`, `fingerprint` and `polygons`: `[{index, vertices, normal, flags (PolyFlags), texture}]`, in local space also each polygon's `origin`, `textureU`, `textureV` and `pan`; the first `limit` of them (256 by default, at most 4096). Positions are rounded to a ten-thousandth.
- The `actors_edit` edit `{action: "move_vertices", actor, vertices, space, before}`:
  - `vertices`: `{from: [x, y, z], to: [x, y, z]}` moves every vertex within 0.1 of `from`, in every polygon that has one there, so the edges it shares stay closed. `{polygon, vertex, to}` moves that one vertex of that polygon only (indices as `map_query` lists them); a corner other polygons share then opens the brush. Up to 4096 moves.
  - `space` as for `map_query`. `before`: the `fingerprint` `map_query` returned; if the brush's polygons changed since, the edit is refused as `stale` (brush_changed).
  - `dryRun: true` makes every check and lists the moves (`preview[].preview.changes`, `{polygon, vertex, from, to}`) without changing anything.
- Checked before anything is written, refused with `details.polygon` naming the polygon at fault (in a plan's error, `details.cause`): each changed polygon keeps its vertices apart (`degenerate`: two neighbours within 0.002 would merge, or no area left), faces the way it did (`flipped`), stays planar within 0.1 units (`non_planar`) and convex (`non_convex`); a CSG brush (add or subtract) that was closed stays closed (`not_closed`) and one that was convex stays convex (`non_convex`). Volumes, movers and sheets are held only to the polygon checks. Also refused: a brush whose location is locked (`locked`), an actor that is not a brush (`not_brush`); the builder brush only through `workflow_request` `brush.setvertices` with `builder: true`. Invalid: a `from` with no vertex near it (`no_vertex`, naming the nearest) and two edits moving one vertex to different places (`conflicting_edits`).
- Limits: a polygon keeps its 3 to 16 vertices and the brush its polygons: vertices move, nothing is added, removed or split. A change of topology (another face, a cut, a split) needs a new brush: read the brush with `space: "local"`, write its polygons with the change into a Map JSON version 2 create with `geometry: "polygons"` (`map_changes_apply`; `scct://docs/map-authoring`) and delete the old one with a version 3 delete. CSG needs closed, convex brushes: build a concave shape from several convex ones.
- After the change: one Undo step (`editor_undo`). The BSP keeps the old shape until `map_build what:"geometry"`, and that rebuild renumbers the BSP surfaces, so read them again before texturing surfaces by index. A rotated brush moves as the viewports show it, but this editor's geometry build ignores a brush's Rotation.

Worked example, raising the high edge of a ramp by 64 units:

1. `map_query {what: "brush", name: "Ramp3"}` lists the ramp's polygons; the high edge's corners are, say, `[1024, 0, 128]` and `[1024, 256, 128]`, and `fingerprint` is `"6c1f0a9e2b7d4410"`.
2. `actors_edit {dryRun: true, edits: [{action: "move_vertices", actor: "Ramp3", before: "6c1f0a9e2b7d4410", vertices: [{from: [1024, 0, 128], to: [1024, 0, 192]}, {from: [1024, 256, 128], to: [1024, 256, 192]}]}]}` checks it. Each corner is in three polygons (the slope, the back and a side), so six vertices of four polygons move; the slope stays planar because both ends of its high edge rise together. One corner alone would bend the slope (`non_planar`, polygon: the slope).
3. The same call without `dryRun` moves them in one Undo step. Then `map_build {what: "geometry"}`.

## map_recover

Runs the editor's **File > Recover Compiled Map** on a compiled map without its dialogs, and saves an editable source map. Recovery rebuilds structural brushes from the compiled BSP's convex cells (`RecoveredVolume<n>`), restores the actors and level settings (PC and common ones), moves embedded meshes and materials into `StaticMeshes\<name>_Assets.usx`, brings back the static lights the cook stripped, rebuilds geometry and paths, carries the original baked lighting over, saves, reopens and verifies the result. A bad cell, polygon, face, brush or portal is left out or stood in for and listed, instead of stopping it. The compiled file is not changed.

- `source` (required): `"OffsD"` or `"OffsD.sdc"` (in `Packages\Maps`), `Packages\Maps\OffsD.sdc`, or a full path to a `.sdc`. A map in `Packages\MapsEd` is refused (reason source_map): open it with `map_file`.
- `name`: the new map's file in `Packages\MapsEd` (ASCII letters, digits and underscores). Default `<source>_Recovered` (other characters become `_`, a leading digit gets `Map_`, kept short), numbered `_2`, `_3`, ... past names whose map, `Packages\Maps` copy, asset package or `MapsEd\Recovery\<name>` folder exist, as the menu does. A taken name is refused (destination_exists) with another suggested.
- `merge`: join the BSP's fragments into fewer, larger brushes and combine matching surfaces (default: the editor's File > Merge Recovered Geometry). If the editor's BSP build cannot reproduce the merged brushes, the error suggests `merge: false`.
- `recoverLights`: bring back the static lights the cook stripped: from the map's editor copy when one with the same lightmaps is found nearby, else from an editor copy of another bake, else stand-ins fitted to the lightmaps (default: the editor's `[MapRecovery] RecoverLights`, on). They only show after a relight; the compiled bake is kept.
- `keepXboxOnly`: keep the Xbox-only actors (PLF_XBOX_ONLY) as common content; by default they are left out and references to them cleared.
- `legacy`: the source is in Packages\MapsEd but is a legacy recovered map (saved in compiled layout by an older RE+) or a compiled map copied there (File > Convert Legacy Recovered Map); without it such a source is refused as `source_map`.
- `discard`: recovery starts with a new map, so unsaved changes are refused (unsaved_changes) unless `discard: true`.
- `maxRows` (0-2000, default 200): report rows in the result.
- `dryRun`: only the checks: the source, the name, unsaved changes, a recovery or Rebuild All Maps already running, and the packages the compiled map imports (missing_packages lists the ones not installed: a missing package would stop the editor at a dialog). The real call runs the same checks first.

Progress: each stage with its percent of the whole. It takes minutes, an hour or more for a big map; the server waits up to three hours. Cancelling stops it at its next stage until it starts saving, and leaves a new, empty map with none of its files. Not an Undo step.

It returns `file`, `seconds`, `counts` (cells, cellFaces, joinedBrushes, brushes, brushFaces, grown, absorbed, splitBack, sheetBrushes, polygons, unifiedSurfaces, actors; cellsLeftOut, brushesLeftOut, unsurfacedWalls, undividedSurfaces, spaceProbes, spaceMisses; lightsKeptInFile, lightsFromEditorCopy, lightsFromOlderCopy, lightsFitted, lightsToReview), `recoverySummary`, `categories` (`{category, count, meaning, action}`), `rows` (`{category, item, detail, actor?, surface?}`), `rowsTotal`, `report` (Recovery.txt), `folder` and `next`. `map_query what:"recovery"` reads the whole report later, with `category`, `limit` and `offset`, also offline with `file`.

Categories: Actor left out (Xbox-only, not recreated), Xbox-only actor kept (keepXboxOnly: look at it, the PC version never showed it), Reference cleared (a property now None), Asset moved (into the asset package: ship it), Thin brush (a sliver brush), Mesh lighting recalculated (a mesh lit afresh), BSP lighting not preserved (a surface that kept a fresh bake; the user can re-bake it alone with Build > Recalculate Selected Lighting). What was left out or stood in for: Cells left out, Brush left out (its space is solid: cut it again if it closed a room), Sheets made non-solid, Wall with no surface (kept invisible), Face given one material, Zone portal left out, Sheet left out, Sheet polygons left out, Polygons left out, Space differs (a point solid in one map and empty in the other: look there; many: merge false), Actor slots cleared. The lights the cook stripped: Lights kept in the file, Editor copy found (it also has the original brushes), Lights from another bake, Stand-in lights, Light to check (look at it before a relight), Lights not recovered. Each category in `categories` carries its meaning and what to do. Ordinary builds keep the recovered bake; Build > Recalculate Lighting replaces all of it.

## map_query

The editor's analyses, measured on the open map without opening their windows. The numbers are the editor's: the server passes them on and does not judge them.

- **`what: "stealth"`**, RE+'s Light and Shadow Map (`lightshadow.scan`): how lit each patch of walkable floor is at a spy's chest height, from the baked lighting and the in-game and dynamic lights, blocked by BSP and static meshes, and banded hidden (darker than 40 of 255 by default), partly visible or exposed (100 or brighter). It returns the area (square units) and share of each band for the whole floor and per zone, the largest connected exposed and hidden regions (patches, area, centroid, extent, zone), and the notes (no baked lighting yet, sampling cut short). `zone` (number or name) and `box {min, max}` narrow it, and a box also narrows the work; `limit` adds that many patch samples, an even spread, with their brightness, baked part and lights part. `options`: `thresholds {hiddenBelow, exposedFrom}`, `patchSize` (16-512 units, default the user's 64), `source` (combined, lights or baked) and `regions` (0-20, default 5). An estimate, not the game's own visibility formula: projectors, movers and light flicker are not counted. Sampling stops at 200,000 patches; a larger `patchSize` or a box covers a big map.
- **`what: "reachability"`**, RE+'s Reachability Map (`reach.run`, `reach.status`, `reach.cells`): where each team can walk from its player starts, with the engine's own collision queries. The editor works it out a few steps at a time between calls, so the first call starts a run (`team`: spy, merc or both, the default) and returns how far it has got with `next`, a call to make again in a few seconds; once it is done the reply has each team's cells and area, the objectives and pickups out of reach on foot and the starts that reach nothing. `box` or `limit` then lists the cells (`cellList`, an even spread of at most `limit`). Opening another map stops a run; a result for a map that changed since is worked out again. It is the same run Build > Reachability Map and Map Check show, so a run of one team is what they show until the next. Ladders, pipes, ledge grabs, zip lines and jumps are not modelled (the only way up is a step), and doors count as open.
- **`what: "performance"`**, RE+'s Render Budget (`renderbudget.scan`): per zone the static meshes, triangles (mesh and BSP), actors, BSP nodes, materials, textures and emitters, against the densest zone of any shipped Versus map (538 meshes, 42,735 triangles, 700 actors, 2,030 BSP nodes, 81 materials, 92 textures, 37 emitters; a mesh above 4,200 triangles is heavy). These are RE+ guidelines, not wiki rules (`[RenderBudget]` in `Reloaded_Editor.ini` changes them). It returns the zones over, the hotspots worst first with their actors, and the costliest meshes (copies, triangles each and in all) for the map or `zone`; `limit` caps the lists (default 10, at most 100). `camera: true` adds what the perspective viewport's camera draws (zones through the portals, triangles, share of the map; the viewport is repainted once); `camera {location, rotation}` measures from there and puts the camera back.

## map_validate

What it checks (`scct://rules` lists every rule with its severities):
- **Spawns:** PlayerStarts for both teams (TeamNumber 0 spy, 1 merc), at least 3 each; spy starts not within 512 units of an objective, the teams not within 768 of each other, every objective within 4096 of a merc start; starts out of solid geometry; objectives the spies can reach through the blockout.
- **Story, Disk Hunt, Deathmatch:** an SMission per mode (GameMode GM_Multi, GM_DiskHunt, GM_DeathMatch); Objectives and Triggers naming real actors of the right kind; no SObjective outside a mission; MinimumObjectives reachable; sector chains (top mission bChained True over GM_Undefined sectors); SFlag with 1-5 drop zones; SComputerObjectiveTrigger about 78 units above the floor, clear of collision, using DominationCaptureTime; SDisk Group 1-3, listed in the Disk Hunt mission, enough for ScoreLimit and Handicap; Deathmatch AtResetEvent switching security off; objective player counts.
- **CamNet:** at least one SCamNetwork (mercs softlock without), exactly one bFirstCam, one closed NextCam/PrevCam loop, collision on.
- **Security:** detectors' Event reaching an SAlarm Tag, motion sensors with volumes, alarms fed and doing something, no SBombTargetObjectiveTrigger locked, MessagePriority 0-5, no SAlarmZoneInfo.
- **Other actors:** LightEffect LE_None/LE_Spotlight/LE_Sunlight (LE_ESpotShadow for Echelon), no bPickable, no duplicated SoftBody, movers with a static mesh, hidden tutorial and sprinkler sprites, ingredient collision and interaction sizes, Events that reach a Tag, fDeathPawnHeight and level SendAtTime.
- **Release:** Map Settings (created, MapName in capitals, RespawnTime 5-15, lives 0-10, TimeLimit 0-20, Modes and ModesStrings aligned), the `<Map>-i` interface textures (Menu/Briefing 256 DXT5, LoadingATT0/DEF0 512 DXT1), the map file name, release package names and `.uas` contents.
- **Geometric events** against the wiki's measurements: ledge grab 208-320 standing, 448 running, 512 co-op, 115 obstacle, 64 pull-up, 32 long; fence 88-128 (96 best); hand-over-hand 216 clearance; ladders an even number of bars, at least 8 (32 units a bar); zip line at most 384 up with 198 clearance (161 tucked); pipes and ladders from the lower end.
- **Folded in:** the Map Design check on blockout pieces (layout, traversal), Map Check rows (zone leaks among them) and the lighting budget.
- **Measured by the editor, when `include` names them:** `stealth`, the Light and Shadow Map at each objective device and on the straight line to it from the nearest spy start: an objective with no hidden floor within 1024 units on its storey (`stealth.objective-exposed`), that line at least 60% exposed (`stealth.route-exposed`, an estimate as the crow flies; `map_query what:"reachability"` shows the way spies really walk), a zone at least 60% exposed (`stealth.exposed-zone`), and most floor without baked lighting (`stealth.unbaked`); these cite `scct://wiki/lighting`, whose Echelon shadows are the spy's cover, and the 60% and 1024 are RE+'s lines. `performance`, the Render Budget: a zone over the shipped maps' densest (`performance.zone-over`) and a mesh heavier than any they place (`performance.heavy-mesh`); no wiki page sets these, so their findings carry `basis: "RE+ guideline"`.

`include` groups: `wiki` (spawns, modes, objectives, CamNet, actors, level, GEs), `design` (Map Design pieces: layout, traversal, reachability), `security` (alarms and detectors), `mapcheck` (the editor's Map Check, zone leaks), `lighting` (the lighting budget), `release` (Map Settings, interface textures, file and package names); and only when named, `stealth` and `performance` (above; they sample the whole map, which takes a while on a big one, and need the open map, not a spec). `profile release` makes 3 starts per team, Map Settings, interface textures, isolated rooms and unreachable objectives errors.

A finding's `fix`:
- On the live map: `{tool, args, note?}`, the tool call that repairs it (`actors_edit` edits; `gameplay`, `security`, `environment`, `map_settings`, `geometric_events` or `blockout` fragments, which change the map's stored spec and build it; `map_build` or `release`).
- For a spec checked offline (`spec` or `path`, and `level_spec_validate`): `{spec: [{pointer, merge | change}], note?}`, the edit of that spec. `merge` is laid over what is at the JSON pointer as the intent tools merge; `change` says in words what to write there. A fix that only the built map can take (`release`, `map_build`, `actors_edit`) keeps its tool call with `live: true`.

## release

Takes a finished map to a shareable release by the wiki's rules (`scct://wiki/map-packaging`, `scct://wiki/sound-browser`, `scct://wiki/map-settings`).

- **`action: check`** (changes nothing) reads the game folder beside this server and, when the map is open, the editor:
  - the file name (ASCII without spaces; the wiki's convention is the first 4 letters of the map name plus a suffix letter, D for the default version: Aquarius -> AquaD);
  - `Packages\MapsEd\<Map>.sdc` (needed to edit the map ever again) and the playable `Packages\Maps\<Map>.sdc` every save writes, not older than it;
  - unique package base names (the engine ignores extensions, so `Textures\X.utx` and `StaticMeshes\X.usx` are one package; name them `<Map>_TXT.utx`, `<Map>_STM.usx`, `Amb_<Map>.uax`, never `<Map>` alone);
  - `Packages\Textures\<Map>-i.utc` with SMapSettings and the four interface textures (Menu and Briefing 256x256 DXT5, LoadingATT0 and LoadingDEF0 512x512 DXT1), and no stray `<Map>-i.utx` (the game ignores it: delete it);
  - `Packages\Sounds\<Map>.uas`, which the wiki says to always build, with Interface (objective sounds, win/lose music) and `Amb_<Map>` (read from the build log RE+ writes beside it; a `.uas` built elsewhere cannot be verified);
  - the packages the map imports (its own must be saved and shipped; the rest must be stock packages players have, never modified: pass `base`, a clean install, to compare them byte for byte);
  - and Optimise Map Assets' suggestions.

  It returns findings `{severity, rule, wikiPage, message, fix}`, `ready`, the archive layout and a `release` block for `map_validate`.
- **`action: sounds`** builds `Packages\Sounds\<Map>.uas` (replacing the old one) from Interface, `Amb_<Map>` and `packages`, at Ogg Vorbis quality 5.0 (Ubisoft's; lower is not recommended). Streamed sounds must be flagged Stream in the Sound Browser first.
- **`action: optimise`** shows Optimise Map Assets' report, or with `packs` (or `suggested: true`) saves the map and makes its release copy with only the assets it uses from those packs, moved inside the map (`destination: map`, the default) or into a new package of its own (`destination: package`, `assetPackage <Map>_<name>`); the working map and the packs end as they were. The copy goes in `<Game>\Releases\<Map>`, or `folder`: a full path inside `<Game>\Releases`, the work folder or `[Mcp] WriteRoots` (the editor refuses any other folder, since with `overwrite` the copy replaces the map's files there).
- **`action: package`** does the same when packs are given, then lists the archive: `Packages\Maps\<Map>.sdc`, `Packages\MapsEd\<Map>.sdc` (keep it: a Maps file cannot be turned back), `Packages\Textures\<Map>-i.utc`, `Packages\Sounds\<Map>.uas` and the map's own packages, with each file's source, size and whether it is there.
- **`action: interface`** imports `images` (menu, briefing, loadingAtt, loadingDef: full paths; PNG, JPEG and BMP are fitted to the slot, TGA and DDS must already be its size) into `<Map>-i`; give Menu the SCCT fade mask (map-settings).

The map must be saved under its release name first (`map_file save_as`). Stock packages are never written: every package this tool writes is the map's own. Files are not undoable.

## actors_edit

Direct edits to live actors, run as one plan and so one Undo step. Each edit names its `actor` by path (`MyLevel.StaticMeshActor12`), object name or `{path, class}`; all are resolved in one query, and a name that matches no actor or several is refused.

- `set {properties}`: Map JSON values (`scct://docs/map-authoring`), every leaf a string: strings JSON-quoted (`"\"Door\""`), enums bare (`DT_StaticMesh`), bools `"True"` / `"False"`, numbers as text, structs complete (Location `{"X":"0","Y":"0","Z":"48"}`), references `Class'Package.Name'` (`StaticMesh'AquaD_STM.Crate'`). The actor's current values are read first and the update is refused as `stale` if they change before it applies. Several `set`s of one actor merge.
- `scale {scale}`: one number is `DrawScale`, `[x, y, z]` is `DrawScale3D` (each positive, at most 1000), written through the same update as `set` (a `set` and a `scale` of one actor merge). A static mesh is drawn at its local box × DrawScale × DrawScale3D; `workflow_request mesh.bounds {actors}` reads where it ends up.
- `move {delta}`, `turn {rotation}` (absolute pitch, yaw, roll; 65536 a turn), `copy {offsets, yaw, pivot}` (one copy per offset; yaw about pivot).
- `drop {surface, align}`: moves the actor until it touches what lies that way, as Drop to Floor does: `surface` 0 down (the default), 1 up, 2 ahead (the way the actor faces), 3 +X, 4 -X, 5 +Y, 6 -Y; `align` turns it to the surface.
- `replace_mesh {to, from}`: the editor's own replace (`replace`, as Find Asset Usages' Replace runs it) on the actor's `StaticMesh`. `to` is the mesh to draw instead (`Package.Group.Name` or `StaticMesh'...'`, loaded); `from` is the mesh it draws now, read from the actor when left out. With `from` and no `actor`, every placed copy of `from` is swapped: every actor whose `StaticMesh` it is (StaticMeshActors, movers, gameplay objects), never a `Skins` entry or a BSP surface. The usage rows are read first and the replace is refused if they change before it runs. Nothing is deleted: `from` stays in its package, and Undo puts it back.
- `delete` (needs `allowDeletes: true`): references to it are left dangling (`map_query what:"wiring"` shows them).
- `copy_properties {from, only}`: pastes another actor's editable properties (`only`: just those names).
- `rename_tag {tag}`: renames the Tag (letters, digits, underscore; unique) and every Event and event group that named it.

The plan moves brush vertices first (one `brush.setvertices` per brush, so several `move_vertices` edits of a brush need one `before`), then runs the Map JSON document (deletes, then the `set` and `scale` updates), then moves, turns, mesh replacements, property pastes, Tag renames, drops and copies. An actor deleted in the call cannot also be updated, have its mesh replaced or its vertices moved; replacing every copy of a mesh leaves out the copies the call deletes.

## assets_import

Imports into the open map's own packages, `<Map>_TXT` for textures and `<Map>_STM` for meshes (or any `<Map>_<name>`, one kind per package), then saves each package that received an asset (`save`, default true; `overwrite` replaces an existing package file after backing it up). The map must be saved under its name first. An asset is never replaced: an existing path is refused.

- **texture**: `.tga`, `.bmp`, `.pcx` or `.dds` with power-of-two sides import as they are; PNG, JPEG, GIF and TIFF become TGA in the work folder first. `format` DXT1, DXT3, DXT5 (the default with `alpha`) or RGBA8; `mips`; `alpha`; `masked`; `lodSet`.
- **staticmesh from `.obj`**, `method: "objimport"` (the default): RE+'s **File > Import OBJ Mesh**. The tool runs `objimport.preview` first and stops there when the import cannot work (more than 5,512 triangles or hull triangles with `split: false`) or a part's name is taken; then `objimport.import`. The editor reads the OBJ, its `.mtl` and the images it names where they are; nothing is copied or converted.
  - `scale`: Unreal units per OBJ unit (1; 100 for a file in metres). `up`: `y` (the default, Blender's usual export) or `z`. A `mesh.export` file comes back with `scale: 100, up: "z"`.
  - `collision`: `parts` (the default: a convex hull per connected part), `groups` (a hull per OBJ object or group), `box`, `polygons` (every triangle collides, which the wiki calls worse for performance), `none`, or `file` (the OBJ's own `UCX_` objects; parts when it has none).
  - `split` (default true): a mesh past 5,512 own or hull triangles, which would crash the game, is cut into parts `<name>`, `<name>_2`, ..., each a static mesh; when a collision tree reaches the editor's 32,767-node cap the import is made again with smaller parts.
  - Materials, slot by slot: a `usemtl` name that is a loaded material's full path (as `mesh.export` names them) is that material; else a loaded material of that name; else the `.mtl`'s `map_Kd` image, imported as a texture into the same package; else the default texture.
  - `created[].mesh` is the first part and `meshes` every part; `collision` is `{mode, hulls, parts}`; the import's warnings come back as warnings; `result` is the editor's report (each part's collision as built, bounds and materials).
- **staticmesh, `method: "ase"`, or an `.ase` file**: an OBJ is converted here into one ASE object (faces triangulated, UVs and `usemtl` materials kept, `map_Kd` as each material's bitmap) and imported with the editor's `STATICMESH IMPORT` (`asset.mesh`). `collision`: `auto` (the file's `MCDCX_` hulls, else every triangle collides, with a warning), `hulls` (refused without them) or `triangles`.

A `dryRun` checks every item and returns each OBJ's preview (parts, hulls, collision, materials, warnings) without importing or writing anything.

## Static meshes

**Finding them.** `map_query what:"assets" kind:"staticmesh" query:"..."` searches the loaded meshes by path, and by the English RE+ gives French asset names: every word of the query must be in the path or its English, so `"metal door"` finds `Porte_Metal01`. Each result has its `gloss` (the path's English, when it has French words) and `bounds`, the mesh's local box in Unreal units. Only loaded packages are searched; a placed copy's mesh is its `StaticMesh` in `map_query what:"actor"`.

**Changing one outside the editor** (the round trip):
1. Export it: `workflow_request {op: "mesh.export", args: {mesh: "Pkg.Group.Name"}}` writes `<Name>.obj`, `<Name>.mtl` and `textures/*.png` in local space (the mesh at its own origin, none of a placed copy's scale or turn) into `<work folder>\meshes\<time>`, or `out` (a full path inside the work folder or `[Mcp] WriteRoots`). The file is in metres, Z up: Unreal (X, Y, Z) is written (X, -Y, Z) × 0.01, as Blender reads it (Forward Y, Up Z). Materials are named by their full path. The result has the files, `vertices`, `faces`, `triangles`, `bounds` (Unreal units) and `fileBounds` (the file's frame), `materials` and `reimport {scale: 100, up: "z"}`.
2. Edit the OBJ in a modelling tool and save it as OBJ in the same units and axes, keeping the material names to keep the materials.
3. Import it under a new name: `assets_import {items: [{kind: "staticmesh", file: ".../<Name>.obj", name: "<Name>_v2", scale: 100, up: "z"}]}` (into `<Map>_STM`, saved), or `workflow_request objimport.import {file, package: "<Map>_STM", name, scale: 100, up: "z"}` and then `package.save`. An existing name is refused: the editor never replaces a mesh, as every actor drawing it would change with no Undo.
4. Check its size: the import's `parts[].bounds` (or `map_query what:"assets"`'s `bounds`) against the export's `bounds`.
5. Swap the placed copies: `actors_edit {edits: [{action: "replace_mesh", from: "Pkg.Group.Name", to: "<Map>_STM.<Name>_v2"}]}` swaps every copy in one Undo step (with `actor`, just that one); `workflow_request mesh.bounds {actors: [...]}` reads their boxes afterwards.
6. Save the map (`map_file save`): it now uses `<Map>_STM`, which ships with it. The old mesh stays in its package; a stock package is never written.

**Exporting what is placed.** `mesh.export {selection: true}` writes the selected static mesh actors and BSP surfaces in world space, as **File > Export > Map to OBJ** with Selection only; `{selection: true, space: "local"}` the selected actors' meshes, each once at its own origin; `{map: true}` the whole built map. An export refuses to replace a file unless `overwrite`.

**Placing an import directly.** `objimport.import` with `at: [x, y, z]` (or `place: true` for the viewport's last click) places each part as a StaticMeshActor there, turned by `rotation` ([pitch, yaw, roll]) and scaled by `drawScale` (one number or three), in one Undo step; its `scale` stays the OBJ's units.

**A mesh's own properties** (its `Materials`, each a material and an `EnableCollision` flag, and the collision settings `object.inspect` lists): for a mesh in the map's own package (`<Map>_STM`, or one imported into MyLevel), read them with `workflow_request object.inspect {path: "<Map>_STM.Crate"}` and change them with `object.set {path, properties, before}`, where `before` is the `values` object.inspect returned (a mesh that changed since is refused as stale) and `properties` are in the form object.inspect gives them; then `package.save {package: "<Map>_STM"}` keeps the change (a MyLevel mesh is saved with the map). Edit > Undo may not reach a mesh's properties: the result's `revert` is the call that puts them back. A stock mesh is never changed: import a copy (steps 1-3) and change that.
