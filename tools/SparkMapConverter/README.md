# Spark Map Converter

Ports a Natural Selection 2 map (a Spark editor `.level` file) into an SCCT editor map: the level's geometry as textured static meshes, its lights as `Engine.Light` actors, its props (Spark `.model` files) as static meshes placed where the level has them, its animated props (a `prop_dynamic` that names an animation) as skeletal meshes that play that animation, and its gameplay entities as notes to work from. It is a Python backend that prepares the same native import jobs as the [R6V Map Converter](../R6VMapConverter/README.md) and reuses that converter's native worker to run them.

## Why static meshes

Spark geometry is a soup of textured faces (vertices, edges, faces with holes), not CSG solids, and nothing in it says which side of a face is solid. It cannot become BSP brushes without rebuilding every room by hand. So the level is cut into static meshes, placed at their original positions inside one large subtractive room, exactly as the R6V converter delivers a Vegas map. The room, zones, portals, spawns and objectives are then built around it in the editor.

## Use

1. Check the map reads, and see what it holds:

   ```
   python Backend/pipeline.py inspect ns2_mymap.level --ns2-root "C:\...\Natural Selection 2\ns2"
   ```

   This prints the format version, triangle counts per material (and whether each `.material` file was found), entity counts, each prop model (found or not, its triangles, materials, bones, animation sequences, blend parameters with their ranges, and collision solids), group names, the size in Unreal units and any warnings.

2. Write a config:

   ```json
   {
     "level": "C:/NS2Maps/ns2_mymap.level",
     "work": "C:/SparkExports/MyMap",
     "package": "MyMap_STM",
     "ns2Roots": ["C:/Steam/steamapps/common/Natural Selection 2/ns2", "C:/NS2Maps/mymap_mod/output"]
   }
   ```

   `ns2Roots` are the folders that hold `materials/...` and `models/...`, searched in order: the game's `ns2` folder, then the map's own mod folder if it ships custom materials or models. Use a short ASCII `work` path and a package name no other package uses.

3. Convert, import and verify in one go (Windows, with the R6V native worker built):

   ```powershell
   ./run_native.ps1 -Config C:\SparkExports\mymap.json -ScctRoot 'C:\Games\SCCT Editing'
   ```

   or only prepare the files, on any system: `python Backend/pipeline.py convert mymap.json`.

   A level with animated props needs the native worker built from this version (`tools/R6VMapConverter/build.ps1`): the worker gained the skeletal import step and the link from each mesh to its animations.

4. Copy the contents of `<work>/SCCT Packages` into your editing folder's `Packages` directory (`StaticMeshes`, `MapsEd` and, with animated props, `Animations`) and open `MapsEd/<package>.sdc`.

Without the native worker, the prepared files import by hand or through the MCP server: textures and `assets/ase/*.ase` with `assets_import` (or the Texture and Static Mesh Browsers), then `Placements.t3d` and `Lights.t3d` with **File > Import**. The Shaders (`SPMnnnn`, one per material, listed in `material-conversion.json`) must exist before the meshes are imported, because the importer finds each material by the bitmap name in the ASE file.

Animated props by hand, after the static mesh package is built and loaded: in the Animation Browser import each `assets/skeletal/A####_<name>.psk` as mesh `A####_<name>` and its `.psa` as animation set `A####_<name>_Anims`, both into the animation package named in `summary.json` (`animPackage`), with no rotation. Then, for each mesh, select it and its animation set and use **Mesh tab > DefaultAnimation > Use Current**, and save the package as `Packages/Animations/<animPackage>.ukx` before importing `Placements.t3d`. `skeletal-inventory.json` lists the pairs. The same link step is the fallback when `validation.json` lists meshes under `skeletalMeshesNotLinked`.

## Options

| Key | Default | Meaning |
| --- | --- | --- |
| `uuPerMetre` | 100 | Scale. A standing SCCT player is about 180 units; an NS2 marine about 1.8 m. |
| `meshSpan`, `maxTriangles` | 4096, 3000 | A mesh is split until it spans no more than this and holds no more triangles than this. |
| `maxTexture` | 1024 | Textures are resized to powers of two no larger than this. |
| `lights`, `lightGain` | true, 16 | Place lights; `LightBrightness` = intensity x brightest colour channel x gain, capped at 255. |
| `recentre` | true | Moves the level so its middle is at the origin (`offsetUnreal` in `summary.json`). |
| `mirror` | false | Mirrors the level east-west. Use it if signs and layouts come out mirrored. |
| `flipWinding` | false | Reverses every triangle. Use it if the meshes come out inside-out. |
| `skipMaterials` | [] | Substrings of material paths whose faces are left out (editor-only or tool materials). |
| `props` | true | Convert the `.model` files the level places and place them. `false` only lists them. |
| `animatedProps` | true | A `prop_dynamic` that names an animation becomes a skeletal mesh playing it. `false`: a static mesh held in that animation's first frame. |
| `blendParameters` | {} | Values for the blend parameters of blended sequences: `{"aim_angle": 90}` for every model, `{"models/x.model": {"aim_angle": 90}}` for one. A parameter left out is 0, held inside its range. |
| `animPackage` | `<package>_ANM` | Name of the animation package (`.ukx`); a trailing `_STM` of the mesh package is dropped first. |
| `flipSkeletalWinding` | false | Reverses the skeletal meshes' triangles only. Use it if animated props come out inside-out while static ones are right. |
| `propMap` | none | A JSON file `{"models/props/x.model": "Package.Group.Mesh"}` (or `{"mesh": ..., "scale": ...}`) naming an SCCT mesh to place for a prop model instead of converting it. |

## Output

| File | Purpose |
| --- | --- |
| `assets/ase/*.ase`, `assets/prepared/*` | The meshes and textures to import. |
| `assets/skeletal/*.psk`, `*.psa` | One skeletal mesh and one animation set per animated model (and per mirrored form). |
| `build-job.json`, `anim-job.json`, `map-job.json`, `reload-job.json` | Native jobs: build the `.usx`; build the `.ukx` (only with animated props); make the map; reopen it and inspect. |
| `skeletal-inventory.json` | Each skeletal mesh: its animation set, bones, sequences (frames, rate, looping) and notes. |
| `Placements.t3d`, `Lights.t3d` | The mesh actors (level, collision, props and animated props), and the lights. |
| `placement-inventory.json` | Every placement with its native properties (also read by `import_to_spec` as `r6v`). |
| `material-conversion.json`, `material-exceptions.json` | Each Spark material's Shader, and those without a source texture (mauve checker). |
| `props-manifest.json` | Every `prop_static` and `prop_dynamic`: model, position, Spark angles, scale, and either the actor and mesh it got (`via`: `converted`, `skeletal` or `propMap`, with the sequence played and any notes) or the reason it was not placed. |
| `lights.json` | Each light's source values and what was written, with ambient lights as notes. |
| `gameplay-hints.json` | Every other entity (tech points, resource points, spawns, locations, doors) in Unreal coordinates. |
| `preview.obj`, `preview.mtl` | The whole converted level with its UVs and its props in place, to check in Blender before an editor run. |
| `summary.json` | Totals, bounds, the offset applied and the limitations below. |

## How it maps

- **Axes and scale.** Spark is right-handed, Y up, in metres. Unreal X, Y, Z are Spark x, z, y times `uuPerMetre`, the same convention the OBJ importer uses.
- **Faces.** The level's own triangulation is used (it includes holes and the editor's ghost vertices). When that chunk is missing or unreadable, faces are triangulated from their edge loops.
- **Texture coordinates.** Spark stores an angle, offset and scale per face (or per mapping group) and projects the texture along the normal. The projection is the one BeigeAlert reverse-engineered for the Blender Spark tools; the stored scale is repeats per metre.
- **Smoothing.** Faces joined by edges marked smooth share a smoothing group; faces that only touch get different groups, so walls stay faceted.
- **Groups.** Faces in a geometry group named `CollisionGeometry` become hidden meshes (group `Collision`, `bHidden=True`); `OcclusionGeometry` and pathing groups are left out and counted.
- **Materials.** Each `.material` file's `albedoMap` becomes the Shader's Diffuse; `opacityMap` (or the albedo's alpha, for shaders whose name says alpha, decal, glass and so on) its Opacity; `emissiveMap` its SelfIllumination. Normal and specular maps are noted and unused.
- **Props.** Each distinct `.model` becomes one static mesh (`P####_<name>`, group `Props`) about the model's own origin, with the model's UVs and its materials converted like the level's (a material shared with the level is imported once). Every `prop_static` and `prop_dynamic` is a `StaticMeshActor` with the prop's position, rotation and scale. Unreal has no negative draw scale to rely on, so a prop with a negative scale gets its own mirrored mesh (`..._mnpp`: x negative, y and z positive) and a positive `DrawScale3D`. Smoothing follows the model's normals: triangles that share a vertex position and normal are smooth with each other.
- **Animated props.** A `prop_dynamic` whose `animation` names a sequence of its model becomes an `SBase.SAnimatedMesh` on a skeletal mesh (`A####_<name>` in the animation package), set to play that sequence from the start of the level: looping when the Spark animation is marked looping, once otherwise. The mesh carries the model's skeleton under one added root bone (`SparkRoot`), its vertex weights and its materials (the same Shaders the static meshes use); the animation set holds only the sequences the level plays, sampled frame for frame at the animation's own rate. A model that names another as its animation model borrows that model's animations, bones matched by name. A prop that names no animation, an unknown one or a single-pose one is a static mesh in that pose. When the model has collision solids, an animated prop gets a hidden static mesh of them beside it (`PC####_<name>`, group `Collision`), since a skeletal mesh has no per-triangle collision.
- **Blends and layers.** A Spark sequence names an animation node: one animation, a blend of several along a blend parameter, or a layer of several. SCCT plays plain keyframes, so each sequence the level uses is played into keyframes when converting. A blend's children are spread evenly from the low end of its parameter's range to the high end (round the range, back to the first, for a blend marked as wrapping), and the two either side of the parameter's value are mixed bone by bone. A layer starts from its first child; each later child is put on top, added where it is a relative animation (an offset: translation added, rotation turned further, scale multiplied) and replacing the bones it moves where it is a pose of its own. Nodes nest. The parameter values come from `blendParameters` and are fixed for the whole sequence; `props-manifest.json` notes the value each blend was baked at. The baked sequence takes its length, rate and looping from the animation that leads it (the heaviest multi-frame animation that is a pose of its own); the others wrap or hold their last frame. A sequence in which nothing moves is a pose, and its prop a static mesh.
- **Collision flags.** A prop with `collidable` off is placed with its actor collision off, and gets no collision mesh.
- **Lights.** `light_point` and `light_spot` become `Engine.Light` with `LightRadius` = range / 25, `EchelonRange`, hue and saturation from the colour, and `LE_Spotlight` with a rotation for spots. `light_ambient` has no actor and is a note.

## Limits

- No BSP, zones, portals, lightmaps or sky from the source: the map is static meshes in an empty subtractive room, in one zone. Run **Build > Render Budget** before planning zones.
- An animated prop plays one sequence, started with the level. A blend parameter is one fixed value per model, not something the game drives: a turret blended along its aim angle holds that angle. Animation tags, attach points and anything a script drove (a door opening on approach) are not carried. How Spark spaces a blend's children and combines a layer's is not documented; the rules above are read from real models (a turret whose five aim poses sit a quarter turn apart with the last repeating the first; sequences layering a relative blend on a base animation) and from the exporter's file layout. A skeletal mesh has no bone scale: bones are placed where Spark has them and made rigid, so motion made by scaling a bone is lost, and the manifest says by how much when it exceeds 2%.
- An animated prop's collision mesh stays in the bind pose; it does not follow the animation. Static props collide by their render triangles; their solids are not used.
- A skeletal mesh's bounds come from its reference pose. An animation that carries the mesh far outside them may be culled early at the edge of view.
- A model that is missing or does not read is listed in `props-manifest.json` and `summary.json` with the reason, and left out. One whose skeleton or animations do not read is still placed as a static mesh, with a note.
- A prop mesh is not split: one model is one mesh however many triangles it has. A skeletal mesh holds at most 65,535 vertices; a larger model falls back to a static mesh.
- NS2 gameplay does not translate. Spawns, objectives, CamNet, doors and ladders are laid out by hand from `gameplay-hints.json`.
- Static mesh collision has to be checked in game, and `CollisionGeometry` meshes need their collision confirmed after import.
- Reading DDS textures needs Pillow. Without it, or for a DDS variant Pillow cannot read, the material gets the checker and an exception line.
- The native path is tied to the editor build in `../R6VMapConverter/Native/compatibility.json` and needs RE+ (the workflow API).

## Validation of this version

- The reader was checked against two real format 4 levels (2010 NS2 alpha maps): every chunk consumed exactly, all entities read, and both convert end to end. Rebuilding the converted geometry as the editor imports it (Y restored, faces reversed) gives floors facing up and walls facing into their rooms.
- On those levels the UV projection puts grid-aligned faces on whole texture repeats, which is what the Spark editor's defaults produce.
- The fallback triangulation matches the area of the levels' own triangulation on 516 of 517 faces.
- The `.model` reader follows the layout BeigeAlert's Blender exporter writes (format 7) and was checked against two real format 3 models (2010 NS2 alpha: 256 and 1,505 vertices, one of them skinned with 59 bones): every chunk framed exactly, the stored triangle order agrees with the stored normals on 97% and 99% of triangles, and both convert with their textures. Placed through the same rotators the actors get and drawn as the editor would hold them, they stand upright on the floor, turned, stretched and mirrored as asked, with faces outward.
- Prop placement is checked numerically: for yawed, pitched, rolled, scaled, negatively scaled and mirrored props, a mesh point moved by the written `Rotation` and `DrawScale3D` lands where Spark's own transform puts it.
- Current formats: the level reader was run on community levels of format 7 and 9 (one with 1,806 faces and 289 entities) with no warnings, and the model reader on nine community models of format 5 and 7, static and skinned, including one with 46 bones, compressed animation curves and scaled bones.
- Skeletons and animations were checked on real models of format 3 and 7 (59 and 46 bones, 40 and 9 animations): both animation layouts are consumed exactly, vertex weights sum to one, and posed frames drawn from Spark's own maths hold together (wings, limbs and a turret's barrel move as wholes).
- The skeletal files were checked by reading them back the way the engine holds them (Y mirrored on import, every bone but the root stored inverted, the conventions RE+'s own model tools were validated with in game) and skinning them: reference poses land on the static conversion to within rounding, animated frames on Spark's pose to within 0.05 units wherever no bone scale is in play, face winding agrees with the model's normals, for plain, mirrored and negatively scaled props. A sample room with looping, one-shot, mirrored and scaled animated props was drawn at three moments from the written files and actor transforms.
- Blends and layers were checked on real models: a turret's `Aim` blend baked at 0, 45, 90, 180 and 270 degrees turns the barrel to those headings, and a format 7 sequence that layers a relative blend over a base animation deforms with its parameter while the base motion stays. Mixing, adding, replacing, wrapping and clip length are checked numerically on a rigged model written in the tests.
- **Not yet checked: pitched and rolled props against the Spark editor.** They rest on the community notes for the order of Spark's angle components. Formats 4 and 6 of the model file are assumed to match their neighbours.
- **Not yet run: the editor.** `run_native.ps1` and the job files mirror the R6V converter's, but no import, material lookup, light or collision result has been seen in SCCT for a Spark map. Treat the first map as the test of winding, mirroring, texture alignment and light levels.
- **Not yet built or run: the native worker's new steps.** `animCommands` and `defaultAnimations` in `ImportWorker.cpp` were written without a Windows compiler or an editor. Unseen in SCCT: the skeletal import of these files, material lookup by name on a skeletal mesh, `SAnimatedMesh` playing on load, and the default animation link, which is found by the same probe the Animation Browser uses (it needs a stock mesh that already has one; the runner offers the stock `.ukx` files for that). If the link is not made the run still passes and `validation.json` lists the meshes to link by hand.
- 40 backend tests pass: `python -m unittest discover -s Tests -v` (set `SPARK_TEST_LEVELS` to a folder of `.level` files and `SPARK_TEST_MODELS` to a folder of `.model` files to include them).

## Provenance

The `.level` layout follows the "Map format documentation" thread on the Unknown Worlds forums (MurphyIdiot, 2013, with later corrections). The texture projection follows BeigeAlert's [Blender Spark Tools](https://github.com/BeigeAlert/Blender_Spark_Tools). The `.model` layout follows the writer in BeigeAlert's [Blender model exporter](https://github.com/BeigeAlert/blender_spark_model_export); no code from it is included; the animation flags and the bone transform's parts follow the same exporter. The `.psk`/`.psa` writer follows the conventions of this repository's model tools (`tools/models/hazmat`). The tool contains no NS2 or SCCT assets; output is generated from the files the user selects.
