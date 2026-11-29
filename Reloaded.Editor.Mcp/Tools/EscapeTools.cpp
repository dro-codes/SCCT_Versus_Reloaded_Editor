// Escape hatches: direct actor edits, raw map-changes documents, any bridge
// op, and console commands. The intent tools and level_build cover most
// work; these reach what they do not.
#include "Common.h"
#include "../../Reloaded.Editor/McpBrushEditModel.h"
#include "../../Reloaded.Editor/McpSafetyModel.h"
#include <set>

namespace Mcp
{
namespace
{
    using namespace Tools;
    namespace S = Tools::Schema;

    std::string PathOf(const Json& identity) { return identity.at("path").get<std::string>(); }
    Json RotationArg(const Json& value)
    {
        if (!value.is_array() || value.size() != 3) throw std::runtime_error("rotation must be [pitch, yaw, roll] in Unreal units (65536 per turn).");
        Json out = Json::array();
        for (const auto& v : value)
        {
            if (!v.is_number() || std::abs(v.get<double>()) > 10000000) throw std::runtime_error("rotation must be [pitch, yaw, roll] in Unreal units (65536 per turn).");
            out.push_back(static_cast<long long>(std::llround(v.get<double>())));
        }
        return out;
    }
    // A number as Map JSON text: at most six decimals, no trailing zeros.
    std::string Decimal(double v)
    {
        if (!std::isfinite(v) || std::abs(v) < 5e-7) v = 0;
        auto text = std::to_string(v);
        while (text.size() > 1 && text.back() == '0') text.pop_back();
        if (!text.empty() && text.back() == '.') text.pop_back();
        return text;
    }
    // scale: one number is DrawScale, [x, y, z] DrawScale3D (positive, at most 1000).
    Json ScaleProperties(const Json& value, const std::string& path)
    {
        const std::string what = "scale for " + path + " is one positive number (DrawScale) or [x, y, z] (DrawScale3D), at most 1000.";
        auto check = [&](const Json& v)
        {
            if (!v.is_number() || !std::isfinite(v.get<double>()) || v.get<double>() <= 0 || v.get<double>() > 1000) throw std::runtime_error(what);
            return Decimal(v.get<double>());
        };
        if (value.is_number()) return {{"DrawScale", check(value)}};
        if (!value.is_array() || value.size() != 3) throw std::runtime_error(what);
        return {{"DrawScale3D", {{"X", check(value[0])}, {"Y", check(value[1])}, {"Z", check(value[2])}}}};
    }
    // A static mesh named as a path or StaticMesh'Path'.
    std::string MeshArg(const Json& value, const std::string& what)
    {
        const auto path = value.is_string() ? Safety::MeshPath(value.get<std::string>()) : std::string();
        if (path.empty()) throw std::runtime_error(what + " is a static mesh's full path, such as \"AquaD_STM.Crate\" or \"StaticMesh'Pkg.Group.Name'\".");
        return path;
    }
    // replace_mesh: the replace op's usage rows (from the usages op) of the
    // actors whose StaticMesh is `from`: those named (lowercased path ->
    // path), or every placed copy when none are, less those the same call
    // deletes (lowercased paths). Each named actor must be among them.
    Json MeshUsages(ToolContext& c, const std::string& from, const std::map<std::string, std::string>& actors, const std::set<std::string>& deleted)
    {
        const auto all = Call(c, "usages", {{"asset", from}});
        Json rows = Json::array();
        std::set<std::string> found;
        for (const auto& row : all.is_array() ? all : Json::array())
        {
            if (!row.is_object() || !row.contains("actor") || !row.at("actor").is_object() || row.value("surface", -1) >= 0) continue;
            if (Lower(row.value("property", std::string())) != "staticmesh" || !row.value("replaceable", false)) continue;
            const auto path = Lower(row.at("actor").value("path", std::string()));
            if (!actors.empty() && !actors.count(path)) continue;
            if (deleted.count(path)) continue;
            rows.push_back(row);
            found.insert(path);
        }
        for (const auto& [key, path] : actors)
            if (!found.count(key)) throw std::runtime_error(path + " does not draw " + from + " (its StaticMesh), so replace_mesh cannot swap it. map_query what:\"actor\" shows its mesh.");
        if (rows.empty()) throw std::runtime_error("No placed actor draws " + from + " as its StaticMesh: nothing to replace.");
        return rows;
    }

    // ----------------------------------------------------------- actors_edit
    // Each edit becomes part of one mcp.plan: brush vertex moves first (one
    // brush.setvertices per brush, against the polygons and placement as
    // they were read), then set, scale and delete as one version 3
    // map-changes document, then moves, turns, mesh replacements, property
    // pastes, Tag renames, drops and, last, copies (which paste actors, so
    // nothing may delete after them). An actor deleted is not also edited.
    ToolResult ActorsEdit(const Json& a, ToolContext& c)
    {
        const auto edits = a.value("edits", Json::array());
        if (!edits.is_array() || edits.empty()) return Fail("edits is a list of {action, actor, ...}.");
        const bool dry = DryRun(a), allowDeletes = Bool(a, "allowDeletes");
        const auto label = Label(a, "actors_edit");
        // Every actor named, resolved in one query. replace_mesh with from
        // and no actor swaps every placed copy.
        auto everyCopy = [](const Json& e) { return e.is_object() && e.value("action", std::string()) == "replace_mesh" && !e.contains("actor") && e.contains("from"); };
        Json named = Json::array();
        for (const auto& e : edits)
        {
            if (everyCopy(e)) continue;
            if (!e.is_object() || !e.contains("actor")) throw std::runtime_error("Every edit needs actor (a path, an object name or {path, class}); replace_mesh takes from instead for every copy of a mesh.");
            named.push_back(e.at("actor"));
            if (e.value("action", std::string()) == "copy_properties")
            {
                if (!e.contains("from")) throw std::runtime_error("copy_properties needs from: the actor whose properties are copied.");
                named.push_back(e.at("from"));
            }
        }
        const auto identities = named.empty() ? Json::array() : Resolve(c, named);
        size_t at = 0;
        std::map<std::string, Json> updates;          // path -> {identity, properties}
        std::vector<std::string> updateOrder;
        std::vector<Json> deletes, moves, turns, renames, pastes, drops, copies;
        // move_vertices: one brush.setvertices per brush (lowercased path), in the order first named.
        std::map<std::string, Json> vertexMoves;
        std::vector<std::string> vertexOrder;
        std::map<std::string, std::string> edited; // replace_mesh and move_vertices actors: lowercased path -> path
        // replace_mesh: (from, to) -> the actors named (none: every copy); and the actors whose mesh is read first.
        std::map<std::pair<std::string, std::string>, std::pair<std::map<std::string, std::string>, bool>> swaps;
        std::vector<std::pair<std::string, std::string>> unread; // path, to
        Json changed = Json::array(), warnings = Json::array();
        std::set<std::string> deleted;
        auto addUpdate = [&](const Json& identity, const Json& properties)
        {
            const auto path = PathOf(identity);
            auto& entry = updates[Lower(path)];
            if (entry.is_null()) { entry = {{"actor", identity}, {"properties", Json::object()}}; updateOrder.push_back(Lower(path)); }
            for (auto it = properties.begin(); it != properties.end(); ++it) entry["properties"][it.key()] = it.value();
        };
        for (const auto& e : edits)
        {
            const auto action = e.value("action", std::string());
            if (everyCopy(e))
            {
                if (!e.contains("to")) throw std::runtime_error("replace_mesh needs to: the static mesh to draw instead.");
                swaps[{MeshArg(e.at("from"), "replace_mesh from"), MeshArg(e.at("to"), "replace_mesh to")}].second = true;
                continue;
            }
            const auto identity = identities.at(at++);
            const auto path = PathOf(identity);
            if (action == "set")
            {
                const auto properties = e.value("properties", Json::object());
                if (!properties.is_object() || properties.empty()) throw std::runtime_error("set needs properties: {\"Property\": \"value\"} for " + path + ".");
                addUpdate(identity, properties);
            }
            else if (action == "scale") addUpdate(identity, ScaleProperties(e.value("scale", Json()), path));
            else if (action == "replace_mesh")
            {
                if (!e.contains("to")) throw std::runtime_error("replace_mesh needs to: the static mesh " + path + " draws instead.");
                const auto to = MeshArg(e.at("to"), "replace_mesh to");
                edited.emplace(Lower(path), path);
                if (e.contains("from")) swaps[{MeshArg(e.at("from"), "replace_mesh from"), to}].first.emplace(Lower(path), path);
                else unread.emplace_back(path, to);
            }
            else if (action == "delete")
            {
                if (!allowDeletes) throw std::runtime_error("Deleting " + path + " needs allowDeletes: true on the call; deletes are never implied.");
                deletes.push_back(identity);
                deleted.insert(Lower(path));
            }
            else if (action == "move") moves.push_back({{"actor", identity}, {"delta", Vector3(e.value("delta", Json()), "move delta for " + path)}});
            else if (action == "turn") turns.push_back({{"actor", identity}, {"rotation", RotationArg(e.value("rotation", Json()))}});
            else if (action == "rename_tag")
            {
                const auto tag = e.value("tag", std::string());
                if (tag.empty()) throw std::runtime_error("rename_tag needs tag, the new Tag for " + path + ".");
                renames.push_back({{"actor", identity}, {"tag", tag}});
            }
            else if (action == "copy_properties")
            {
                const auto from = identities.at(at++);
                pastes.push_back({{"from", from}, {"target", identity}, {"only", e.value("only", Json::array())}});
            }
            else if (action == "drop") drops.push_back({{"actor", identity}, {"surface", e.value("surface", 0)}, {"align", e.value("align", false)}});
            else if (action == "move_vertices")
            {
                // Checked here as the editor checks them, so a malformed list
                // never reaches it; the geometry checks are the editor's.
                const auto vertices = e.value("vertices", Json());
                try
                {
                    BrushEdit::ParseEdits(vertices, "vertices");
                    BrushEdit::World(e.value("space", Json()));
                }
                catch (const Bridge::Error& error) { throw Bridge::Error(error.code, std::string(error.what()) + " (move_vertices of " + path + ")", error.reason, error.details); }
                // One step per brush: a second step would find the brush the
                // first one moved (and its before stale).
                const auto space = e.value("space", Json("world"));
                const auto key = Lower(path);
                auto found = vertexMoves.find(key);
                if (found == vertexMoves.end())
                {
                    Json args{{"brush", identity}, {"edits", vertices}, {"space", space}};
                    if (Has(e, "before")) args["before"] = e.at("before");
                    vertexMoves.emplace(key, std::move(args));
                    vertexOrder.push_back(key);
                }
                else
                {
                    auto& args = found->second;
                    if (args.at("space") != space) throw std::runtime_error("move_vertices of " + path + " are given in both world and local space; give them in one.");
                    if (Has(e, "before"))
                    {
                        if (args.contains("before") && args.at("before") != e.at("before")) throw std::runtime_error("move_vertices of " + path + " carry different before fingerprints; read the brush once and use that one.");
                        args["before"] = e.at("before");
                    }
                    for (const auto& vertex : vertices) args["edits"].push_back(vertex);
                }
                edited.emplace(key, path);
            }
            else if (action == "copy")
            {
                Json list = Json::array();
                for (const auto& offset : e.value("offsets", Json::array()))
                {
                    Json copy{{"after", Vector3(offset, "copy offset for " + path)}};
                    if (e.contains("yaw")) { copy["yaw"] = e.at("yaw"); copy["turn"] = true; copy["pivot"] = Vector3(e.value("pivot", Json::array({0, 0, 0})), "copy pivot"); }
                    list.push_back(copy);
                }
                if (list.empty()) throw std::runtime_error("copy needs offsets: [[dx, dy, dz], ...], one per copy of " + path + ".");
                copies.push_back({{"members", Json::array({identity})}, {"copies", list}});
            }
            else throw std::runtime_error("action is set, move, turn, scale, copy, drop, delete, replace_mesh, copy_properties, rename_tag or move_vertices (got \"" + action + "\").");
            if (action != "copy") changed.push_back(path);
        }
        for (const auto& key : updateOrder)
            if (deleted.count(key)) throw std::runtime_error("An actor cannot be both deleted and updated in one call: " + PathOf(updates[key].at("actor")) + ".");
        for (const auto& [key, path] : edited)
            if (deleted.count(key)) throw std::runtime_error("An actor cannot be both deleted and edited in one call: " + path + ".");
        // The mesh each replace_mesh without from replaces: what the actor draws now.
        if (!unread.empty())
        {
            Json paths = Json::array();
            for (const auto& [path, to] : unread) paths.push_back(path);
            const auto found = Call(c, "actors.query", {{"names", paths}, {"fields", Json::array({"StaticMesh"})}, {"limit", 5000}}).value("actors", Json::array());
            for (const auto& [path, to] : unread)
            {
                std::string from;
                for (const auto& actor : found)
                    if (Lower(actor.value("path", std::string())) == Lower(path) && actor.contains("values") && actor.at("values").contains("StaticMesh"))
                        from = actor.at("values").at("StaticMesh").is_string() ? Safety::MeshPath(actor.at("values").at("StaticMesh").get<std::string>()) : std::string();
                if (from.empty()) throw std::runtime_error(path + " draws no static mesh that can be read, so replace_mesh has nothing to replace; give from, the mesh it draws.");
                swaps[{from, to}].first.emplace(Lower(path), path);
            }
        }
        for (const auto& swap : swaps)
            if (Lower(swap.first.first) == Lower(swap.first.second)) throw std::runtime_error("replace_mesh from and to are both " + swap.first.first + ".");

        Json plan{{"steps", Json::array()}};
        int n = 0;
        auto add = [&](const std::string& op, Json args) { plan["steps"].push_back(Step("e" + std::to_string(++n), op, std::move(args))); };
        for (const auto& key : vertexOrder) add("brush.setvertices", vertexMoves.at(key));
        if (!updates.empty() || !deletes.empty())
        {
            // The values every update and delete is checked against, read now.
            Json operations = Json::array();
            for (const auto& identity : deletes)
                operations.push_back({{"op", "delete"}, {"actor", identity}, {"before", Call(c, "magic.inspect", {{"actor", identity}}).value("values", Json::object())}});
            for (const auto& key : updateOrder)
            {
                const auto& update = updates[key];
                operations.push_back({{"op", "update"}, {"actor", update.at("actor")}, {"before", Call(c, "magic.inspect", {{"actor", update.at("actor")}}).value("values", Json::object())},
                                      {"properties", update.at("properties")}});
            }
            const auto map = Call(c, "authoring.mapid").value("map", std::string());
            Json document{{"format", "scct.map-changes"}, {"version", 3}, {"map", map}, {"description", label}, {"operations", operations}};
            if (!deletes.empty()) document["allowDeletes"] = true;
            add("authoring.apply", {{"document", document}});
        }
        if (!moves.empty()) add("placement.move", {{"moves", moves}, {"label", label}});
        if (!turns.empty()) add("placement.turn", {{"changes", turns}, {"label", label}});
        // The editor's replace (Find Asset Usages' Replace) on the usage rows
        // read now; it refuses if they changed before it runs. The old mesh
        // stays in its package.
        for (const auto& [meshes, who] : swaps)
        {
            const auto rows = MeshUsages(c, meshes.first, who.second ? std::map<std::string, std::string>() : who.first, deleted);
            if (who.second)
                for (const auto& row : rows) changed.push_back(row.at("actor").value("path", std::string()));
            add("replace", {{"usages", rows}, {"source", meshes.first}, {"replacement", meshes.second}});
        }
        for (const auto& paste : pastes)
        {
            auto copied = Call(c, "props.copy", {{"actor", paste.at("from")}});
            auto properties = copied.value("properties", Json::array());
            if (!paste.at("only").empty())
            {
                std::set<std::string> only;
                for (const auto& name : paste.at("only")) only.insert(Lower(name.get<std::string>()));
                Json kept = Json::array();
                for (const auto& p : properties) if (only.count(Lower(p.value("name", std::string())))) kept.push_back(p);
                properties = kept;
            }
            if (properties.empty()) throw std::runtime_error("Nothing to copy from " + PathOf(paste.at("from")) + (paste.at("only").empty() ? "." : " among the properties named in only."));
            add("props.paste", {{"targets", Json::array({paste.at("target")})}, {"properties", properties}});
        }
        for (const auto& rename : renames)
        {
            const auto preview = Call(c, "tag.preview", {{"actor", rename.at("actor")}, {"tag", rename.at("tag")}});
            warnings.push_back("Renaming the Tag of " + PathOf(rename.at("actor")) + " also changes " + Count(preview.value("changes", Json::array()).size(), "Tag or Event slot") +
                               " that named the old Tag.");
            add("tag.rename", {{"preview", preview}});
        }
        for (const auto& drop : drops)
        {
            add("select", {{"actors", Json::array({drop.at("actor")})}});
            add("placement.drop", {{"surface", drop.at("surface")}, {"align", drop.at("align")}});
        }
        for (const auto& copy : copies)
        {
            Json args = copy;
            args["label"] = label;
            add("placement.copy", args);
        }
        const auto result = RunPlan(c, plan, label, dry);
        Outcome o;
        if (dry)
        {
            const auto rows = PreviewRows(result);
            o.summary = "Dry run: " + Count(plan["steps"].size(), "step") + ", " + Count(rows.size(), "preview row") + "; nothing changed.";
            o.extra = {{"preview", rows}, {"plan", plan}};
            // A step that would fail as the map is now (a vertex move that
            // would bend or open its brush) says why.
            if (result.is_object() && result.contains("errors"))
            {
                o.extra["errors"] = result.at("errors");
                o.summary += " " + Count(result.at("errors").size(), "step") + " would fail: see errors.";
            }
            o.warnings = warnings;
            return Done(c, o, false);
        }
        const auto steps = result.value("steps", Json::object());
        for (auto it = steps.begin(); it != steps.end(); ++it)
            if (it.value().is_object() && it.value().contains("created"))
                for (const auto& created : (it.value().at("created").is_array() ? it.value().at("created") : Json::array({it.value().at("created")}))) o.created.push_back(created);
        o.summary = "Edited " + Count(changed.size(), "actor") + (o.created.empty() ? "" : ", created " + Count(o.created.size(), "copy", "copies")) + " in one Undo step.";
        if (!deletes.empty()) o.summary += " Deleted " + Count(deletes.size(), "actor") + ".";
        o.changed = changed;
        if (!vertexMoves.empty())
            warnings.push_back("Brush vertices moved: the BSP keeps the old shape until map_build what:\"geometry\", and its surface indices change with that rebuild "
                               "(read them again before texturing surfaces by index).");
        o.warnings = warnings;
        o.extra = {{"steps", steps}};
        if (!moves.empty() || !deletes.empty() || !vertexMoves.empty())
            o.next.push_back(Next("map_build", "Moved, reshaped or deleted brushes need a geometry rebuild.", {{"what", "geometry"}}));
        o.next.push_back(Next("map_validate", "Check the map against the wiki rules."));
        return Done(c, o, true);
    }

    // ----------------------------------------------------- map_changes_apply
    ToolResult ChangesApply(const Json& a, ToolContext& c)
    {
        if (!Has(a, "document") || !a.at("document").is_object()) return Fail("document is a scct.map-changes object (docs: scct://docs/map-authoring, schema scct://schema/map-changes).");
        const auto& document = a.at("document");
        if (document.value("format", std::string()) != "scct.map-changes")
            return Fail("document.format must be \"scct.map-changes\" (a scct.level-spec goes to level_build; a scct.map-authoring export is not a change file).");
        if (!document.contains("operations") || !document.at("operations").is_array() || document.at("operations").empty()) return Fail("document.operations is a non-empty list.");
        const bool dry = DryRun(a);
        const auto label = Label(a, "map_changes_apply");
        Json args{{"document", document}};
        if (Has(a, "baseDirectory")) args["baseDirectory"] = String(a, "baseDirectory");
        Outcome o;
        if (dry)
        {
            const auto preview = Call(c, "authoring.preview", args, label, false, 600000);
            const auto rows = preview.value("rows", Json::array());
            Json shown = rows.size() > 300 ? Json(rows.begin(), rows.begin() + 300) : rows;
            o.summary = "Preview: " + preview.value("tally", Count(rows.size(), "change")) + ". Nothing changed; call again without dryRun to apply.";
            o.extra = {{"rows", shown}, {"rowCount", rows.size()}, {"tally", preview.value("tally", Json())}};
            if (preview.contains("warnings")) o.warnings = preview.at("warnings");
            return Done(c, o, false);
        }
        const auto result = Call(c, "authoring.apply", args, label, false, 900000);
        if (result.is_object() && result.contains("identities") && result.at("identities").is_object())
            for (auto it = result.at("identities").begin(); it != result.at("identities").end(); ++it) o.created.push_back({{"id", it.key()}, {"identity", it.value()}});
        Json deletedList = result.is_object() ? result.value("deleted", Json::array()) : Json::array();
        for (const auto& op : document.at("operations"))
            if (op.is_object() && op.value("op", std::string()) == "update" && op.contains("actor") && op.at("actor").is_object()) o.changed.push_back(op.at("actor").value("path", std::string()));
        o.summary = "Applied the change file in one Undo step: " + Count(o.created.size(), "object") + " created, " + Count(o.changed.size(), "update") + ", " + Count(deletedList.size(), "delete") + ".";
        o.extra = {{"deleted", deletedList}, {"result", result}};
        bool brushes = !deletedList.empty();
        for (const auto& op : document.at("operations")) brushes = brushes || (op.is_object() && op.contains("geometry"));
        if (brushes) o.next.push_back(Next("map_build", "Brushes changed: rebuild geometry.", {{"what", "geometry"}}));
        o.next.push_back(Next("map_validate", "Check the map against the wiki rules."));
        return Done(c, o, true);
    }

    // ------------------------------------------------------ workflow_request
    ToolResult Request(const Json& a, ToolContext& c)
    {
        const auto op = RequireString(a, "op");
        const auto args = Object(a, "args");
        const auto* policy = Bridge::FindPolicy(op);
        if (!policy) return Fail("The bridge has no op \"" + op + "\". scct://docs/ops lists every op with its policy and arguments.");
        if (policy->policy == Bridge::Policy::Blocked) return Fail(op + " is not available over MCP: it opens editor windows, undoes blindly or skips the staleness checks (scct://docs/ops).");
        if (policy->policy == Bridge::Policy::Raw) return Fail("Console commands go through editor_exec.");
        // A recovery runs for up to hours and is cancelled when its call times
        // out, which here is 15 minutes; inside a plan a cancel would not reach
        // it at all. map_recover checks first, waits long enough and reports
        // progress.
        const std::string recover = "map.recover runs through the map_recover tool, which checks first, waits up to 3 hours and reports each stage: "
                                    "call map_recover {source, name, merge, keepXboxOnly, dryRun} instead.";
        if (op == "map.recover") return Fail(recover, {{"code", Bridge::Code::Refused}, {"reason", "use_map_recover"}, {"next", Json::array({Next("map_recover", "Recover the compiled map.")})}});
        if (op == "mcp.plan")
        {
            const auto plan = Plan::Parse(args);
            for (const auto& entry : Plan::Ordered(plan))
                if (entry.second->op == "map.recover")
                    return Fail("map.recover cannot run inside a plan (step \"" + entry.second->id + "\"). " + recover,
                                {{"code", Bridge::Code::Refused}, {"reason", "not_in_plan"}, {"next", Json::array({Next("map_recover", "Recover the compiled map on its own.")})}});
        }
        const bool dry = DryRun(a);
        const auto label = Label(a, "workflow_request " + op);
        const auto result = op == "mcp.plan" ? RunPlan(c, args, label, dry) : Call(c, op, args, label, dry, 900000);
        if (!Bridge::Mutates(policy->policy)) return Ok({{"op", op}, {"result", result}}, op + " (read) returned.");
        Outcome o;
        o.summary = dry ? "Dry run of " + op + ": nothing changed." : "Ran " + op + ".";
        o.extra = {{"op", op}, {"policy", Bridge::PolicyName(policy->policy)}, {"result", result}};
        if (dry) o.extra["preview"] = PreviewRows(result);
        o.next.push_back(Next("map_validate", "Check the map against the wiki rules."));
        return Done(c, o, !dry);
    }

    // ----------------------------------------------------------- editor_exec
    ToolResult Exec(const Json& a, ToolContext& c)
    {
        const auto command = RequireString(a, "command");
        if (command.size() > 1000 || command.find_first_of("\r\n") != std::string::npos) return Fail("command is one console line of at most 1000 characters.");
        if (DryRun(a)) return Ok({{"dryRun", true}, {"command", command}}, "Dry run: would run the console command \"" + command + "\"; nothing changed.");
        const auto result = Call(c, "exec", {{"command", command}}, Label(a, "editor_exec"), false, 300000);
        Outcome o;
        o.summary = std::string(result.value("ok", false) ? "The editor ran" : "The editor did not accept") + " \"" + command + "\".";
        o.extra = {{"ok", result.value("ok", false)}, {"output", result.value("output", std::string())}};
        return Done(c, o, true);
    }
}

void RegisterEscapeTools(Registry& registry)
{
    {
        Tool t;
        t.name = "actors_edit";
        t.title = "Edit actors";
        t.description =
            "Direct edits to existing actors, all in one Undo step. Each edit is {action, actor (path such as MyLevel.Light12, object name, or {path, class})}:\n"
            "- set {properties: {Prop: value}}: Map JSON values, every leaf a string (scct://docs/tool-reference#actors_edit); refused if the actor "
            "changed since it was read.\n"
            "- move {delta:[x,y,z]}, turn {rotation:[pitch,yaw,roll]} (absolute, 65536 per turn), scale {scale: n (DrawScale) or [x,y,z] (DrawScale3D)}, "
            "drop {surface: 0 down (default), 1 up, 2 ahead, 3-6 +X -X +Y -Y; align}, copy {offsets:[[dx,dy,dz]...], yaw?, pivot?} (a copy per offset).\n"
            "- replace_mesh {to, from?}: its StaticMesh becomes to; from without actor: every placed copy of from.\n"
            "- delete (needs allowDeletes: true; references to it dangle: map_query wiring).\n"
            "- copy_properties {from, only?:[names]}: paste another actor's editable properties.\n"
            "- rename_tag {tag}: renames the Tag (letters, digits, underscore; unique) and every Event or event group that named it.\n"
            "- move_vertices {vertices: [{from, to}], space, before}: a brush's vertices (scct://docs/tool-reference).\n"
            "New gameplay: prefer the intent tools or level_build (wiki defaults, scct://wiki/*).";
        // The description says what each action's fields mean.
        Json edit = S::Object({{"action", {{"type", "string"}, {"enum", {"set", "move", "turn", "scale", "copy", "drop", "delete", "replace_mesh", "copy_properties", "rename_tag", "move_vertices"}}}},
                               {"actor", S::Actor({})},
                               {"properties", {{"type", "object"}}},
                               {"delta", S::Vector3({})},
                               {"rotation", S::Vector3({})},
                               {"scale", {{"type", {"number", "array"}}, {"items", {{"type", "number"}}}}},
                               {"offsets", {{"type", "array"}, {"items", S::Vector3({})}, {"maxItems", 1000}}},
                               {"yaw", {{"type", "integer"}, {"minimum", -65536}, {"maximum", 65536}}},
                               {"pivot", S::Vector3({})},
                               {"from", S::Actor({})},
                               {"to", {{"type", "string"}}},
                               {"only", {{"type", "array"}, {"items", {{"type", "string"}}}}},
                               {"surface", {{"type", "integer"}, {"minimum", 0}, {"maximum", 6}}},
                               {"align", {{"type", "boolean"}}},
                               {"tag", {{"type", "string"}}},
                               {"vertices", {{"type", "array"}}},
                               {"space", {{"enum", {"world", "local"}}}},
                               {"before", {{"type", "string"}}}},
                              {"action"});
        t.inputSchema = S::Mutating(S::Input({{"edits", S::Array(edit, "The edits, applied together.", 1000)},
                                              {"allowDeletes", S::Boolean("Required for any delete. Default false.")}},
                                             {"edits"}));
        t.outputSchema = S::MutationOutput();
        t.destructive = true;
        t.run = [](const Json& a, ToolContext& c) { return Guarded([&] { return ActorsEdit(a, c); }); };
        registry.Add(std::move(t));
    }
    {
        Tool t;
        t.name = "map_changes_apply";
        t.title = "Apply a map-changes file";
        t.description =
            "Applies a scct.map-changes document (docs: scct://docs/map-authoring; schema: scct://schema/map-changes) in one Undo step: create actors and "
            "components, update with before, link events, version 2 package loads, texture imports and saves (run first, not undoable) and polygon brushes, "
            "version 3 deletes (allowDeletes and the exact map id; map \"*\" is refused for deletes). A texture or save may only write the map's own "
            "<Map>_<name> package (or a texture into MyLevel): another is refused with reason not_map_owned (or package_name, interface_package), and any "
            "before the map's first save with unsaved_map. dryRun returns the editor's preview rows (Add, Modify, Move, Delete, Link, Package, Surface) "
            "without changing anything. The result maps each create id to the actor made (created[].identity). Prefer level_build for whole levels: it "
            "writes these documents with the wiki defaults.";
        t.inputSchema = S::Mutating(S::Input({{"document", S::Free("The scct.map-changes document.")},
                                              {"baseDirectory", S::String("Folder that relative texture file paths in the document are relative to.")}},
                                             {"document"}));
        t.outputSchema = S::MutationOutput();
        t.destructive = true;
        t.run = [](const Json& a, ToolContext& c) { return Guarded([&] { return ChangesApply(a, c); }); };
        registry.Add(std::move(t));
    }
    {
        Tool t;
        t.name = "workflow_request";
        t.title = "Call a bridge op";
        t.description =
            "Runs one RE+ workflow op by name, {op, args}, for what no other tool covers. scct://docs/ops lists every op with its policy and arguments. The "
            "bridge's op policies still apply: blocked ops (UI windows, light.set, blind undo) are refused, console commands go through editor_exec, edits "
            "are one Undo step and honour approval and dryRun, and mcp.plan plans are checked for order first. The editor's refusals apply too: "
            "authoring.apply texture/save operations and objimport.import only write the map's own packages (not_map_owned, unsaved_map), optimise.release "
            "only writes inside <Game>\\Releases, the work folder and [Mcp] WriteRoots (outside_write_roots). Results come back unchanged.";
        t.inputSchema = S::Mutating(S::Input({{"op", S::String("The op, such as security.actors or camera.order.")}, {"args", S::Free("The op's arguments.")}}, {"op"}));
        t.destructive = true;
        t.run = [](const Json& a, ToolContext& c) { return Guarded([&] { return Request(a, c); }); };
        registry.Add(std::move(t));
    }
    {
        Tool t;
        t.name = "editor_exec";
        t.title = "Run a console command";
        // The editor's own deny list (McpSafetyModel.h), so this never drifts from what it refuses.
        std::string denied;
        for (const auto* command : Safety::DeniedCommands()) denied += (denied.empty() ? "" : ", ") + std::string(command);
        t.description =
            "Runs one editor console command and returns its output. Off unless the user sets [Mcp] AllowRawExec=1 in System\\Reloaded_Editor.ini. Refused "
            "(code refused): commands that quit, run files of commands, replace, save, load, import or export the map, packages or files, or undo blindly: " + denied +
            " (reason denied_command; use map_file, editor_undo, assets_import and the other tools); any FILE= outside the work folder and [Mcp] "
            "WriteRoots (outside_write_roots); any PACKAGE= other than the map's own <Map>_<name>, <Map>-i, Amb_<Map> or MyLevel (not_map_owned); and "
            "more than one command (| or a line break: code invalid). Console commands bypass the staleness checks and may not be undoable: a last resort.";
        t.inputSchema = S::Mutating(S::Input({{"command", S::String("The console command, one line.")}}, {"command"}));
        t.outputSchema = S::MutationOutput();
        t.destructive = true;
        t.run = [](const Json& a, ToolContext& c) { return Guarded([&] { return Exec(a, c); }); };
        registry.Add(std::move(t));
    }
}
}
