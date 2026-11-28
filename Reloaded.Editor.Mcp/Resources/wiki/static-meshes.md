# Static Meshes

Source: https://github.com/AllyPal/SCCT_Versus_Reloaded_Editor/wiki/Static-Meshes

Static Meshes are 3D models, usually made in external modelling tools such as 3ds Max or Blender and then imported into the Unreal Editor.
- They are stored in video memory, which makes them very efficient.
- They can be moved, rotated and scaled.
- They support more complex geometry than other types of object.

## Static Mesh Browser

- The **Static Mesh Browser** imports Static Meshes in the **ASCII Scene Export (ASE)** format.
- To export an imported mesh, select it in its package and choose `Export ASE`.
- ASE is an older standard, so some software does not export it by default:
  - Blender needs an add-on: DarklightGames `io_scene_ase`, https://github.com/DarklightGames/io_scene_ase.
  - Newer versions of 3ds Max still support ASE export.

## Convert to Static Mesh

`Convert to Static Mesh` turns **additive** BSP geometry into Static Meshes.
- **Subtractive brushes cannot be converted.**
- Several selected Static Meshes can also be combined into a single mesh.

Steps:
1. Select one or more brushes or Static Meshes in the map.
2. Right-click a selected item, hover over `Convert` and choose `To Static Mesh`.
3. The **Convert to Static Mesh** dialog appears. It is image-only; its fields are described below.

**New Static Mesh**

| Field | Description |
|---|---|
| `Package` | The package the new Static Mesh is saved in. |
| `Group` | Optional group name. Leave it blank for no group. |
| `Name` | The new Static Mesh's name. It **must be unique across objects, packages and groups**. |

**Prefab**

| Option | Description |
|---|---|
| `Create Prefab for Selection` | Makes a Prefab from the selected objects, so the operation can be undone later. The Prefab needs its own unique `Package`, `Group` and `Name`. |

**Collision Objects**

| Option | Description |
|---|---|
| `Group collision objects from selection` | Groups the collision objects of all selected meshes into a single Collision Object. Avoid self-intersecting meshes, which cause collision problems. |
| `Set 1 selected actor as the collision object` | One mesh acts as the collision object; the others are ignored. |
| `Set 1st face of selection as the collision object` | The first selected face is the collision object. |
| `Set grouped bounding box as the collision object` | A bounding box around all selected meshes is the collision object. |
| `No collision object` | Every mesh is used as collision, which is **worse for performance**. |

> **TIP:** keeping geometry as BSP can be the better choice: BSP gets better **lightmaps** than Static Mesh vertex lighting.

## Select Static Meshes

`Edit` → `Select Static Meshes...` opens a dialog listing every Static Mesh in the map. The search bar filters by Static Mesh name.

## How the MCP tools apply this

Finding meshes:
- `map_query what:"assets" kind:"staticmesh" query:"..."` searches the loaded meshes by path or by the English RE+ gives French names ("metal door" finds `Porte_Metal01`), with each mesh's `gloss` and local `bounds`. Only loaded packages are searched.

Placing meshes:
- `environment` / spec `geometry.meshes[{id, mesh: "StaticMesh'Pkg.Grp.Name'", at, yaw, scale, fit: "floor"}]` places `StaticMeshActor`s.
- The mesh's local bounds, from `map_query what:"assets" kind:"staticmesh"`, are used to sit it on the floor.
- Movers, `SGamePlayObject`s and tutorial paths take a `StaticMesh` the same way.
- `actors_edit` changes placed meshes in one Undo step: `scale` (DrawScale, or `[x, y, z]` for DrawScale3D), `drop` onto a surface, and `replace_mesh` (one actor, or with `from` every placed copy of a mesh) through the editor's own Replace.
- `workflow_request mesh.bounds {actors}` reads where placed meshes end up (their world boxes).

Importing:
- `assets_import` brings models in as static meshes in a map-owned `<Map>_STM` package and saves it. An OBJ goes through RE+'s Import OBJ Mesh: convex hull collision objects (a hull per connected part by default, so not every triangle collides), parts past the game's 5,512 collision triangles, and the `.mtl`'s textures. `method: "ase"` imports an ASE instead, as the Static Mesh Browser does.
- `workflow_request objimport.import` places the parts as it imports them (`at`, `rotation`, `drawScale`).
- An existing mesh is never replaced: import under a new name and swap the placed copies with `replace_mesh`.

Exporting and editing:
- `workflow_request mesh.export {mesh}` writes a mesh as OBJ (metres, Z up, with its textures as PNG) to edit in Blender or another tool; re-import it with `scale: 100, up: "z"` (`scct://docs/tool-reference#static-meshes` has the round trip). `{selection: true}` or `{map: true}` exports placed geometry as File > Export > Map to OBJ does.
- Converting brushes to static meshes (Convert to Static Mesh) is a manual editor step (spike S7). The tools report the steps instead.

Caution: replacing materials on stock StaticMesh packages modifies those packages. The tools never write a stock package (the release checks refuse them too): change a copy in `<Map>_STM`.
- Rules: `release.package-names`, `release.naming-convention`
