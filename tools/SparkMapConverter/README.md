# Spark Map Converter

Ports a Natural Selection 2 map (a Spark editor `.level` file) into an SCCT editor map: the level's geometry as textured static meshes, its lights as `Engine.Light` actors, its props (Spark `.model` files) as static meshes placed where the level has them, and its gameplay entities as notes to work from. It is a Python backend that prepares the same native import jobs as the [R6V Map Converter](../R6VMapConverter/README.md) and reuses that converter's native worker to run them.

## Why static meshes

Spark geometry is a soup of textured faces (vertices, edges, faces with holes), not CSG solids, and nothing in it says which side of a face is solid. It cannot become BSP brushes without rebuilding every room by hand. So the level is cut into static meshes, placed at their original positions inside one large subtractive room, exactly as the R6V converter delivers a Vegas map. The room, zones, portals, spawns and objectives are then built around it in the editor.

## Use

1. Check the map reads, and see what it holds:

   ```
   python Backend/pipeline.py inspect ns2_mymap.level --ns2-root "C:\...\Natural Selection 2\ns2"
   ```

   This prints the format version, triangle counts per material (and whether each `.material` file was found), entity counts, each prop model (found or not, its triangles and materials), group names, the size in Unreal units and any warnings.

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

4. Copy the contents of `<work>/SCCT Packages` into your editing folder's `Packages` directory and open `MapsEd/<package>.sdc`.

Without the native worker, the prepared files import by hand or through the MCP server: textures and `assets/ase/*.ase` with `assets_import` (or the Texture and Static Mesh Browsers), then `Placements.t3d` and `Lights.t3d` with **File > Import**. The Shaders (`SPMnnnn`, one per material, listed in `material-conversion.json`) must exist before the meshes are imported, because the importer finds each material by the bitmap name in the ASE file.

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
| `propMap` | none | A JSON file `{"models/props/x.model": "Package.Group.Mesh"}` (or `{"mesh": ..., "scale": ...}`) naming an SCCT mesh to place for a prop model instead of converting it. |

## Output

| File | Purpose |
| --- | --- |
| `assets/ase/*.ase`, `assets/prepared/*` | The meshes and textures to import. |
| `build-job.json`, `map-job.json`, `reload-job.json` | Native jobs: build the `.usx`; make the map; reopen it and inspect. |
| `Placements.t3d`, `Lights.t3d` | The mesh actors (level, collision and props), and the lights. |
| `placement-inventory.json` | Every placement with its native properties (also read by `import_to_spec` as `r6v`). |
| `material-conversion.json`, `material-exceptions.json` | Each Spark material's Shader, and those without a source texture (mauve checker). |
| `props-manifest.json` | Every `prop_static` and `prop_dynamic`: model, position, Spark angles, scale, and either the actor and mesh it got (`via`: `converted` or `propMap`) or the reason it was not placed. |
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
- **Lights.** `light_point` and `light_spot` become `Engine.Light` with `LightRadius` = range / 25, `EchelonRange`, hue and saturation from the colour, and `LE_Spotlight` with a rotation for spots. `light_ambient` has no actor and is a note.

## Limits

- No BSP, zones, portals, lightmaps or sky from the source: the map is static meshes in an empty subtractive room, in one zone. Run **Build > Render Budget** before planning zones.
- Props are static scenery in their bind pose. Bones, animations, attach points and the model's physics shapes are not read, so an animated `prop_dynamic` (a door, a fan) stands still and a prop collides, if at all, by its render triangles. A model that is missing or does not read is listed in `props-manifest.json` and `summary.json` with the reason, and left out.
- A prop mesh is not split: one model is one mesh however many triangles it has.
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
- **Not yet checked: a current-format model.** Formats 4 to 6 are assumed to use one of the two vertex records seen (88 bytes, or 92 with a colour); any other size is refused. Pitched and rolled props rest on the community notes for the order of Spark's angle components.
- **Not yet checked: a current-format level.** The newer record layouts (vertex and edge smoothing flags, ghost vertices and smoothed normals, layer data on entities, wide strings) follow the community format notes and are covered only by levels written in the tests. The reader refuses a chunk that fits no known layout instead of guessing, so run `inspect` on a real community map first and report any warning or error.
- **Not yet run: the editor.** `run_native.ps1` and the job files mirror the R6V converter's, but no import, material lookup, light or collision result has been seen in SCCT for a Spark map. Treat the first map as the test of winding, mirroring, texture alignment and light levels.
- 31 backend tests pass: `python -m unittest discover -s Tests -v` (set `SPARK_TEST_LEVELS` to a folder of `.level` files and `SPARK_TEST_MODELS` to a folder of `.model` files to include them).

## Provenance

The `.level` layout follows the "Map format documentation" thread on the Unknown Worlds forums (MurphyIdiot, 2013, with later corrections). The texture projection follows BeigeAlert's [Blender Spark Tools](https://github.com/BeigeAlert/Blender_Spark_Tools). The `.model` layout follows the writer in BeigeAlert's [Blender model exporter](https://github.com/BeigeAlert/blender_spark_model_export); no code from it is included. The tool contains no NS2 or SCCT assets; output is generated from the files the user selects.
