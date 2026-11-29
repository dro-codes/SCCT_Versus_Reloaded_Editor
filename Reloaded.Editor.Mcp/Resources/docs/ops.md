# Bridge ops

`workflow_request {op, args}` runs one op of the editor's workflow bridge by name, for what no other tool covers. The editor enforces each op's policy whatever the client asks:
- **read** ops change nothing in the map (a selection or camera move at most).
- **undoable** ops change the map inside an Undo step; the joinable ones can share one Undo step with the rest of an `mcp.plan`.
- **file** ops write files or packages (map saves, imports) and are not undoable; packages are only the map's own.
- **build** and **process** ops build the map or start and end processes.
- **raw** is a console command, off unless `[Mcp] AllowRawExec=1` (`editor_exec`).
- **blocked** ops are never run over the pipe: they open windows, undo blindly or skip the staleness checks.

Every op that changes something runs as a one-step plan, so approval, dry runs, the history file and the one Undo step apply to it. The undo ops and `exec` run on their own and cannot go inside a plan. Arguments are given as `args`; an op whose arguments are not listed here takes `{}` or the names shown, which come from `Reloaded.Editor/WorkflowTools.cpp`. Actors are `{path, class}` identities (from `actors.query` or `map_query`).

## Read

- `editor.state` {} → {open, level, generation, revision, contentRevision, mapKey, mapFile, map, levelPath, dirty, canUndo, canRedo, undoMark, geometryBuilds, version}
- `log.tail` {since, max} → {lines: [{seq, level, text}], last}
- `approval.status` {ticket} → {status: pending|approved|done|denied|stale|cancelled, outcome}
- `blob.read` {blob, offset, size} → {data (base64), eof}
- `blob.free` {blob}
- `actors` {selected}
- `actors.query` {classes, tags, names, near {at, radius}, box {min, max}, selected, fields, limit (500, at most 5000), cursor} → {actors: [{path, class, name, tag, event, position, rotation, selected, hidden, values}], total, next}
- `map`
- `map.file`
- `settings.inspect` {} → the LevelInfo {actor, level, generation, values, schema, unavailable}
- `authoring.mapid` {} → {map}
- `authoring.schema` {classes} → {classes: {class: {schema, choices, writable}}}
- `authoring.export` {} → {blob, size} (read it with blob.read)
- `authoring.preview` {document, baseDirectory} → {rows, tally, identities}; refuses texture and save operations as authoring.apply does
- `assets.search` {kind, query, limit} → {assets: [{path, kind, bounds}]}
- `view.screenshot` {viewport, maxEdge, camera {location, rotation}, frame} → {png, width, height, viewport, camera {location, rotation, mode, FovAngle, OrthoZoom}}: camera is the one the picture was taken from (mode 13 is the top view)
- `view.capture`
- `view.restore` {view}
- `mapcheck.run` {} → {rows: [{severity, group, check, message, actors, surfaces}], summary}
- `lighting.budget` {}
- `scene.trace` {segments: [{from, to}]} → {hits: [{hit, at, normal, actor}]}
- `ge.list` {} → {elements}: only the GEs Map Design recorded placing ({kind, points, members, command}); ge.add records none
- `ge.scan` {box {min, max}, kinds, max (500, at most 5000)} → {ges: [{index, kind, points, hash, raw, params}], total, matched, returned, truncated, counts, note, timing {exportMs, scanMs, exportBytes}, unparsed}: every GE in the map, stock and placed by hand, read from a MAP EXPORT to a temporary file (deleted after; the export is most of the time). kinds: LG, HOH, PIPE, LADDER, ZL, FENCE, POLE or the spec names; box keeps a GE with a point in it or its line through it. index is the GE's place in the export, not an ID: match GEs across scans by hash
- `object.inspect` {path}
- `mapsettings.get` {}
- `mcp.sidecar.get` {} → {sidecar}
- `props.copy` {actor}
- `design.pieces` {} → {pieces, elements}
- `design.scene`
- `design.grid`
- `design.view`
- `design.bspowners`
- `design.builds`
- `design.spawns`
- `design.clearances`
- `placement.selection`
- `security.actors`
- `light.list`
- `objective.actors`
- `stage.actors`
- `stage.read`
- `stage.preview` {plan}
- `optimise.report` {base}
- `magic.classes`
- `magic.assets` {type, classes}
- `magic.inspect` {actor}
- `magic.json.export` {actor}
- `camera.snapshot`
- `brush.visibility`
- `usages` {asset}
- `connections` {actor}
- `surface.brushes`
- `mesh.bounds`
- `brush.snap.bounds` {surfaces}
- `vertex.selection`
- `stairs.state` {surfaces}
- `tag.preview` {actor, tag}
- `assembly.capture` {members, position, rotation}
- `emitterlib.list`
- `emitterlib.packs`
- `emitterlib.cache`
- `emitterlib.problems`
- `emitterlib.categories`
- `emitterlib.selected`
- `emitterlib.capture` {members, map}
- `skins.settings`
- `objectiveplayers.state`
- `conveyor.state`
- `mover.selected` {} → the SMover selected in the Mover Workbench
- `mover.state` {actor} → the mover's keys, settings and current pose
- `mover.outline` {actor} → the mover's path outline for the viewports
- `mover.candidates` {actor} → actors that could trigger this mover
- `prefab.counts` {} → how many linked instances each prefab has
- `prefab.instances` {} → the linked prefab instances in the open map
- `prefab.selectinstance` {} → selects the actors of the instance under the selection
- `prefab.selectall` {assembly} → selects every instance of a prefab
- `objimport.preview` {file, package, group, name, scale, up} → previews an OBJ import without writing

## Undoable

- `mcp.plan` (not joinable) {label, pre, steps, post, dryRun}: steps are {id, op, args, optional}; {"$bind": {step, ptr}} in an argument takes a value from an earlier step's result. pre runs first (loads, imports, saves; not undoable), steps are one Undo step and roll back together, post runs after (builds, texturing, Map Check, saves, screenshots), each on its own; an optional post step may fail. Deletes come before any add. A dialog the bridge does not know stops the plan at that step (dialog_blocked, with details stoppedAt, ran, wrote, built, rolledBack). scct://schema/build-plan
- `undo.call` (not joinable) {call} → {call, done, steps}: undoes MCP call n while its steps are the newest (refused: not_newest, already_undone, gone; invalid: unknown_call for a call the editor has no record of)
- `undo.steps` (not joinable) {count} → {done}
- `redo.steps` (not joinable) {count} → {done}
- `authoring.apply` {document, baseDirectory} → {identities: {create id: {path, class}}, deleted}; texture and save operations only into the map's own <Map>_<name> package (a texture also into MyLevel), else refused before anything runs: not_map_owned, package_name (<Map>, Amb_<Map>, or a base name another kind of package has), interface_package (<Map>-i), unsaved_map (the map has no file yet); a load alone is allowed
- `select` {actors, focus}
- `design.block` {spec, position, rotation, previous}
- `design.blockbatch` {items}
- `design.align` {scene, axis, mode, spacing}
- `design.layer` {members, hidden, locked, group, groupAction}
- `design.polyflags` {flags, members}
- `design.repairflags`
- `design.sendtolast` {members}
- `design.flags` {members, hidden, locked}
- `design.group` {members, group, action}
- `design.translate` {members, delta}
- `design.lift` {position, width, length, thickness, rise, moveTime}
- `design.tempstart` {class, team, position, rotation}
- `design.register` {pieces, elements}
- `design.unregister` {members}
- `mcp.sidecar.set` {sidecar}
- `placement.drop` {surface, align}
- `placement.move` {moves: [{actor, delta}]}
- `placement.turn` {changes: [{actor, rotation}]}
- `placement.copy` {members, copies}
- `props.paste` {targets, properties}
- `start.create` {class, team, position, rotation}
- `alarm.locks` {alarm, targets}
- `security.create` {class, position, rotation, properties}
- `security.sensor` {low, high, properties}
- `security.link` {detector, alarm}
- `security.outputs` {alarm, targets}
- `security.unlink` {detector}
- `security.delete` {actor}
- `security.move` {actor, position, rotation, properties}
- `stage.apply` {plan}
- `objectiveplayers.set` {objective, min, max, open}
- `objectiveplayers.playlevel` {players}
- `objectiveplayers.targets` {mission, sizes, op}
- `conveyor.add`
- `conveyor.sync`
- `camera.order` {snapshot, paths, loop, detach}
- `camera.add` {snapshot, paths, loop}
- `magic.component` {snapshot, class}
- `magic.key` {snapshot, key}
- `magic.json.import` {snapshot, document}
- `magic.edit` {snapshot, changes}
- `magic.create` {class, event, trigger, geometry, group}
- `magic.link` {event, target, trigger, group}
- `objective.add` {owner, class}
- `replace` {usages, source, replacement}
- `tag.rename` {preview}
- `assembly.place` {definition, position, rotation, bindings}
- `emitterlib.place` {entry, id, name, position, rotation}
- `brush.visibility.set` {category, action}
- `builder.fit`
- `builder.fit.brush`
- `vertex.portal`
- `vertex.snap` {axes}
- `brush.snap` {axes, surfaces}
- `stairs.smooth` {surfaces}
- `stairs.remove` {surfaces}
- `settings.edit` {snapshot (from settings.inspect), changes {property: value}}
- `ge.add` {command: ZL|HOH|PIPE|LADDER|FENCE|POLE|LG, points} → {command, points}: the editor's GE ADD, pipes and ladders low end first; it keeps no record (ge.scan finds the GE)
- `ge.delete` {} → runs the editor's GE DELETE, which deletes whatever GEs the user has selected in the editor (GE mode); whether Undo brings them back is not confirmed yet. It takes no target: the bridge can neither select a GE nor see which is selected. Ask the user to select the GE, ge.scan before and after, and report the difference; no tool calls it for you
- `surface.texture` (not joinable) {texture, surfaces | brushes, faces}: faces by where their normal points (floor, ceiling, +X, -X, +Y, -Y)
- `mover.path` {actor, path, label} → sets the mover's keyframe path
- `mover.settings` {actor, changes} → changes the mover's settings (InitialState, MoveTime, …)
- `mover.wire` {actor, trigger} → wires a trigger to the mover
- `prefab.place` {assembly, position, rotation, bindings} → places a linked prefab instance
- `prefab.update` {} → updates a prefab definition from the selected instance
- `prefab.break` {} → breaks the link on the selected instance (its actors stay as ordinary actors)

## File

- `map.new` {discard} → editor.state
- `map.open` {path, discard} → editor.state; a compiled map in Packages\Maps is refused as compiled_map (use `map.recover`)
- `map.save` {path, overwrite} → {file}
- `map.recover` {source, destination, merge, recoverLights, keepXboxOnly, legacy, discard, maxRows} → {ok, file, source, merge, recoverLights, keepXboxOnly, seconds, summary, counts, categories, rows, rowsTotal, report, folder}; a dry run → {dryRun, source, destination, merge, recoverLights, keepXboxOnly, imports, missing, sourceBytes, checks}. Only on its own: workflow_request refuses it (use_map_recover), and in a plan (not_in_plan; the server refuses any plan holding it, the editor one of more than one step); map_recover runs it. Progress {stage, stageIndex, percent}; cancellable until it saves. Refused: source_map, destination_exists, unsaved_changes, missing_packages (details.missing), busy
- `asset.texture` {file, package, group, name, format, mips, masked, alphaTexture, lodSet}: the map's own package only
- `asset.mesh` {file (.ase), package, group, name, collision}: the map's own package only
- `package.save` {package, overwrite}: the map's own package only
- `object.set` {path, properties}
- `interface.texture` {slot: Menu|Briefing|LoadingATT0|LoadingDEF0, file}
- `minimap.apply` {floors, framing, style, objectives, spawns, meshes, briefing, briefingFloor}
- `uas.build` {packages, quality}
- `mapsettings.set` {changes}
- `optimise.release` {packs, destination: map|package, assetPackage, folder, overwrite}: the map must be saved (unsaved_map); folder (default <Game>\Releases\<Map>) a full path only inside <Game>\Releases, the work folder or [Mcp] WriteRoots, else refused as outside_write_roots, so overwrite only replaces files there; assetPackage the map's own <Map>_<name>
- `conveyor.prepare`
- `emitterlib.save` {entry, members, map}
- `emitterlib.delete` {id}
- `emitterlib.update` {id}
- `objimport.import` {file, package, group, name, scale, up, collision, split, partTriangles, place} → imports an OBJ as a static mesh (File > Import OBJ Mesh); over MCP it and the .mtl's textures go only into MyLevel (the default, the map itself) or the map's own <Map>_<name> package such as <Map>_STM, else refused before anything runs: not_map_owned, package_name (<Map>, Amb_<Map>, or a base name another kind of package has), unsaved_map (a <Map>_ package before the map's first save)
- `prefab.save` {name, members} → saves the selection as a new prefab in the library

## Build

- `build.all` {} → {ok, log}
- `design.build` {} : the Map Design geometry build

## Process

- `editor.quit` {discard}
- `play.level` {}: needs [Mcp] AllowPlay=1

## Raw

- `exec` {command} → {ok, output}; needs [Mcp] AllowRawExec=1 (use editor_exec). Even then refused: a command starting with QUIT, EXIT, RELAUNCH, DEBUG, EXEC, MAP NEW/LOAD/SAVE/IMPORT/EXPORT, OBJ SAVEPACKAGE/EXPORT/IMPORT/LOAD, SAVEMAPPROP, LOADMAPPROP, TEXTURE IMPORT/EXPORT, STATICMESH IMPORT/EXPORT, MESH IMPORT, BRUSH IMPORT/EXPORT, DUMPINT, TRANSACTION or AUDIO, read word by word as the console reads it (denied_command); a FILE= anywhere outside the work folder and WriteRoots (outside_write_roots); a PACKAGE= other than MyLevel or the map's own (not_map_owned); more than one command, | or a line break (invalid)

## Blocked

- `light.set` {actor, properties}
- `design.removestart` {start}
- `design.play` {start, position, rotation, launch}
- `package.preview` {map}
- `map.setfile` {file}
- `emitterlib.restore`
- `skins.apply` {slots, models, goggles}
- `skins.remove`
- `preview.open`
- `preview.show` {entry}
- `preview.capture` {path}
- `preview.clear`
- `preview.close`
- `preview.state`
- `preview.attach` {hwnd}
- `preview.detach`
- `preview.step` {seconds}
- `preview.camera` {camera}
- `characters.open`
- `characters.show` {slots, models}
- `characters.capture` {path}
- `characters.clear`
- `characters.close`
- `characters.state`
- `characters.camera` {camera}
- `mover.preview` {actor, position, rotation} → moves the live mover to a preview pose outside the undo model
- `mover.restore` {} → restores a mover from its preview pose
