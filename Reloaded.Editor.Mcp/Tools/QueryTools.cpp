// Reading the map: map_query, view_screenshot, plan_render.
#include "Common.h"
#include "LiveGes.h"
#include "../Embedded.h"
#include "../RecoveryReportModel.h"
#include "../AnalysisReportModel.h"
#include <set>
#if !defined(RE_MCP_STANDALONE) && __has_include("../PlanRender.h")
#include "../PlanRender.h"
#include "../ViewOverlay.h"
#define RE_MCP_RENDER 1
#endif
#if !defined(RE_MCP_STANDALONE) && __has_include("../LevelSpecCompiler.h")
#include "../LevelSpecCompiler.h"
#define RE_MCP_SPEC 1
#endif

namespace Mcp
{
namespace
{
    using namespace Tools;
    namespace S = Tools::Schema;

    // The first limit items; meta says how many there were.
    Json Page(const Json& list, size_t limit, Json& meta)
    {
        if (!list.is_array()) return list;
        meta["total"] = list.size();
        if (list.size() <= limit) return list;
        meta["truncated"] = true;
        meta["shown"] = limit;
        return Json(list.begin(), list.begin() + static_cast<std::ptrdiff_t>(limit));
    }
    Json WithoutSchema(Json inspected, bool schema)
    {
        if (!schema && inspected.is_object()) inspected.erase("schema");
        return inspected;
    }
    std::string Team(const std::string& team) { return team == "0" ? "spy" : team == "1" ? "merc" : "team " + team; }
    // Every live actor as actors.query returns them, a page at a time.
    Json AllActors(ToolContext& c, Json query, size_t cap, Json& meta)
    {
        Json actors = Json::array();
        query["limit"] = 5000;
        for (;;)
        {
            const auto page = Call(c, "actors.query", query);
            for (const auto& a : page.value("actors", Json::array())) actors.push_back(a);
            meta["total"] = page.value("total", actors.size());
            if (!page.contains("next") || page.at("next").is_null() || actors.size() >= cap) break;
            query["cursor"] = page.at("next");
        }
        if (actors.size() > cap) { meta["truncated"] = true; actors.erase(actors.begin() + static_cast<std::ptrdiff_t>(cap), actors.end()); }
        return actors;
    }
    Json Filters(const Json& a)
    {
        Json q = Json::object();
        for (const char* key : {"classes", "tags", "names", "near", "box", "selected", "fields", "cursor"}) if (Has(a, key)) q[key] = a.at(key);
        return q;
    }
    Json Bounds(const Json& edges)
    {
        Workflow::Vector low{}, high{};
        bool any = false;
        for (const auto& edge : edges)
            for (const auto& point : edge)
            {
                if (!point.is_array() || point.size() != 3) continue;
                for (size_t k = 0; k < 3; ++k)
                {
                    const double v = point[k].get<double>();
                    if (!any) low[k] = high[k] = v;
                    else { low[k] = std::min(low[k], v); high[k] = std::max(high[k], v); }
                }
                any = true;
            }
        return any ? Json{{"min", low}, {"max", high}} : Json();
    }
    // design.scene without its wireframes: each brush's bounds instead.
    Json DesignItems(const Json& scene)
    {
        Json out = Json::array();
        for (auto item : scene)
        {
            if (item.contains("edges"))
            {
                const auto bounds = Bounds(item.at("edges"));
                if (!bounds.is_null()) item["bounds"] = bounds;
                item["edgeCount"] = item.at("edges").size();
                item.erase("edges");
            }
            out.push_back(std::move(item));
        }
        return out;
    }

    // ------------------------------------------------- map_query recovery
    // Recovery.txt of the open map, or of file: a Recovery.txt, the folder
    // holding one, or a map (name or .sdc path) whose report is in
    // Packages\MapsEd\Recovery\<map>. Read from disk, so with file it works
    // without the editor.
    std::filesystem::path RecoveryFile(const Json& a, ToolContext& c, std::string& map)
    {
        namespace fs = std::filesystem;
        if (!Has(a, "file"))
        {
            const auto state = Call(c, "editor.state");
            const auto open = state.value("mapFile", std::string());
            if (open.empty())
                throw std::runtime_error("The open map has no file, so it has no Recovery Report. Pass file: the recovered map's name (such as \"OffsD_Recovered\") or its Recovery.txt.");
            map = Recovery::Stem(open);
            return InPackages(c, Recovery::ReportFile(map));
        }
        const auto given = RequireString(a, "file");
        auto path = fs::path(std::u8string(given.begin(), given.end()));
        std::error_code error;
        if (const auto folded = Lower(given); folded.rfind("packages\\", 0) == 0 || folded.rfind("packages/", 0) == 0) path = InPackages(c, given.substr(9));
        if (Lower(PathText(path.extension())) == ".txt") { map = PathText(path.parent_path().filename()); return path; }
        if (fs::is_directory(path, error)) { map = PathText(path.filename()); return path / "Recovery.txt"; }
        map = Recovery::Stem(given);
        // A map file elsewhere keeps its report beside it, as Packages\MapsEd does.
        if (path.has_parent_path() && Lower(PathText(path.extension())) == ".sdc") return path.parent_path() / "Recovery" / fs::path(std::u8string(map.begin(), map.end())) / "Recovery.txt";
        return InPackages(c, Recovery::ReportFile(map));
    }
    ToolResult RecoveryReport(const Json& a, ToolContext& c)
    {
        std::string map;
        const auto file = RecoveryFile(a, c, map);
        std::ifstream in(file, std::ios::binary);
        if (!in)
            return Fail("There is no Recovery Report at " + PathText(file) + ": " + (Has(a, "file") ? "check the name" : "the open map was not made by map_recover or File > Recover Compiled Map") +
                        ", or its Recovery folder was removed. file takes the recovered map's name, the folder or the Recovery.txt.");
        std::string text;
        text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        if (text.size() > 64u * 1024 * 1024) return Fail(PathText(file) + " is larger than a Recovery Report can be.");
        const auto report = Recovery::Parse(Recovery::Utf8Text(text));
        std::set<std::string> wanted;
        for (const auto& name : Strings(a, "category")) wanted.insert(Lower(name));
        Json rows = Json::array();
        for (const auto& row : report.rows)
            if (wanted.empty() || wanted.count(Lower(row.value("category", std::string())))) rows.push_back(row);
        const auto limit = static_cast<size_t>(Integer(a, "limit", 200, 1, 5000));
        const auto offset = static_cast<size_t>(Integer(a, "offset", 0, 0, 10000000));
        Json page = Json::array();
        for (size_t i = offset; i < rows.size() && page.size() < limit; ++i) page.push_back(rows[i]);
        const auto tally = Recovery::Tally(Recovery::Counts(report.rows));
        Json out{{"file", PathText(file)}, {"map", map}, {"summary", report.summary}, {"facts", report.facts}, {"notes", report.notes}, {"categories", tally},
                 {"rows", page}, {"rowsTotal", rows.size()}, {"rowsAll", report.rows.size()}, {"offset", offset}};
        if (!report.assetPackage.empty()) out["assetPackage"] = report.assetPackage;
        if (report.declared >= 0) out["declared"] = report.declared;
        if (offset + page.size() < rows.size()) out["nextOffset"] = offset + page.size();
        std::string line = "Recovery Report of " + map + " (" + PathText(file) + "): ";
        if (report.rows.empty()) line += report.clean ? "nothing to report, everything came back cleanly." : "no rows.";
        else
        {
            line += Count(report.rows.size(), "item") + ": " + Recovery::TallyLine(tally) + ".";
            if (!wanted.empty()) line += " " + Count(rows.size(), "row") + " in the categories asked for.";
            if (!page.empty()) line += " Rows " + std::to_string(offset + 1) + "-" + std::to_string(offset + page.size()) + " of " + std::to_string(rows.size()) + " below";
            else line += " No rows at offset " + std::to_string(offset);
            line += out.contains("nextOffset") ? "; pass offset " + out.at("nextOffset").dump() + " for more." : ".";
        }
        if (!wanted.empty() && rows.empty())
            for (const auto& name : wanted)
                if (!Recovery::FindCategory(name)) line += " \"" + name + "\" is not a report category (they are listed in categories).";
        if (!report.summary.empty()) line += "\n" + report.summary;
        if (!tally.empty()) line += "\n" + Recovery::TallyText(tally);
        line += Recovery::RowsText(page);
        // The text holds the summary, the tally and the rows already: the JSON
        // after it adds the rest, and structuredContent carries everything.
        Json rest = out;
        for (const char* key : {"summary", "categories", "rows"}) rest.erase(key);
        auto result = Ok(rest, line);
        result.structured = out;
        return result;
    }

    // ------------------------------------------------------------ map_query
    ToolResult Query(const Json& a, ToolContext& c)
    {
        const auto what = RequireString(a, "what");
        if (what == "recovery") return RecoveryReport(a, c);
        const auto limit = static_cast<size_t>(Integer(a, "limit", what == "actors" ? 200 : 500, 1, 5000));
        const bool schema = Bool(a, "includeSchema");
        Json meta = Json::object();
        if (what == "summary")
        {
            auto summary = MapSummary(c);
            std::string text = "No map is open.";
            if (summary.value("open", false))
            {
                const auto& m = summary.at("map");
                text = (m.value("file", std::string()).empty() ? std::string("Unsaved map") : m.value("file", std::string())) + (m.value("dirty", false) ? " (unsaved changes)" : "") +
                       ": " + Count(summary.at("actors").value("total", size_t{0}), "actor") + "; spawns " + std::to_string(summary.at("spawns").value("spy", 0)) + " spy / " +
                       std::to_string(summary.at("spawns").value("merc", 0)) + " merc; " + Count(summary.at("story").value("missions", Json::array()).size(), "mission") + ", " +
                       Count(summary.at("story").value("objectives", size_t{0}), "objective") + "; " + Count(summary.at("cameras").value("count", size_t{0}), "CamNet camera") + ".";
            }
            return Ok(summary, text);
        }
        if (what == "actors")
        {
            auto q = Filters(a);
            q["limit"] = limit;
            const auto r = Call(c, "actors.query", q);
            const auto shown = r.value("actors", Json::array()).size();
            std::string text = "Showing " + std::to_string(shown) + " of " + std::to_string(r.value("total", shown)) + " matching actors";
            if (r.contains("next") && !r.at("next").is_null()) text += "; pass cursor " + r.at("next").dump() + " for the next page";
            return Ok(r, text + ".");
        }
        if (what == "actor")
        {
            if (!Has(a, "actor")) return Fail("what actor needs actor: a path such as MyLevel.Light12, an object name, or {path, class}.");
            const auto identity = Resolve(c, Json::array({a.at("actor")})).at(0);
            auto inspected = WithoutSchema(Call(c, "magic.inspect", {{"actor", identity}}), schema);
            try
            {
                auto links = Call(c, "connections", {{"actor", identity.at("path")}});
                Json linkMeta = Json::object();
                inspected["links"] = Page(links, 100, linkMeta);
                if (linkMeta.value("truncated", false)) inspected["linksTotal"] = linkMeta.at("total");
            }
            catch (const std::exception& e) { inspected["linksError"] = e.what(); }
            return Ok(inspected, identity.at("path").get<std::string>() + " (" + identity.at("class").get<std::string>() + "): " +
                                     Count(inspected.value("values", Json::object()).size(), "editable property", "editable properties") +
                                     ". Edit with actors_edit (action set); values are the before every edit must match.");
        }
        if (what == "brush")
        {
            // brush.polygons (McpBrushEditModel.h); the builder brush too, by name.
            const auto brush = Has(a, "name") ? a.at("name") : Has(a, "actor") ? a.at("actor") : Json();
            if (brush.is_null()) return Fail("what brush needs name: the brush's path (MyLevel.Brush3), object name or {path, class}.");
            Json q{{"brush", brush}, {"space", String(a, "space", "world")}};
            if (Has(a, "limit")) q["max"] = (std::min)(limit, size_t{4096});
            const auto r = Call(c, "brush.polygons", q);
            std::string shape = r.value("csg", std::string("?")) + (r.value("closed", false) ? ", closed" : ", open");
            if (r.contains("convex") && r.at("convex").is_boolean()) shape += r.at("convex").get<bool>() ? ", convex" : ", concave";
            std::string text = (r.contains("brush") ? r.at("brush").value("path", std::string()) : std::string()) + " (" + shape + "): " +
                               Count(r.value("polygonCount", size_t{0}), "polygon") + ", " + Count(r.value("vertexCount", size_t{0}), "vertex", "vertices") + " in " +
                               r.value("space", std::string("world")) + " space";
            if (r.value("truncated", false)) text += "; the first " + std::to_string(r.value("shown", size_t{0})) + " are listed (raise limit)";
            return Ok(r, text + ". Move vertices with actors_edit move_vertices, before: its fingerprint (scct://docs/tool-reference).");
        }
        if (what == "level")
        {
            auto settings = WithoutSchema(Call(c, "settings.inspect"), schema);
            return Ok(settings, "The LevelInfo's editable properties (Level Properties in the wiki: level-properties). Change them through map_settings or level_build.");
        }
        if (what == "mapsettings")
        {
            auto settings = WithoutSchema(Call(c, "mapsettings.get"), schema);
            if (!settings.value("editable", false))
                return Ok(settings, "No Map Settings to read (" + String(settings, "reason") + "): " + String(settings, "message") + " saved and textures describe the file on disk.");
            return Ok(settings, "Map Settings (SMapSettings, " + String(settings, "path") + ") as the editor holds them; saved and textures describe " + String(settings, "package") +
                                    ".utc on disk. Change them with map_settings; values are the before mapsettings.set checks.");
        }
        if (what == "object")
        {
            const auto path = RequireString(a, "path");
            auto object = WithoutSchema(Call(c, "object.inspect", {{"path", path}}), schema);
            return Ok(object, path + ": " + Count(object.value("values", Json::object()).size(), "editable property", "editable properties") +
                                  (object.value("writable", false) ? "; workflow_request object.set {path, properties, before} changes it (not undoable: its result has revert)."
                                                                   : "; read-only over MCP (" + String(object, "reason") + "): only the map's own packages are written."));
        }
        if (what == "schema")
        {
            const auto classes = Strings(a, "classes");
            if (classes.empty()) return Fail("what schema needs classes, such as [\"SBase.SMission\", \"Engine.PlayerStart\"].");
            const auto r = Call(c, "authoring.schema", {{"classes", classes}});
            return Ok(r, "Property schemas of " + Join(classes) + ": kinds, enum choices and whether Map JSON can write each property.");
        }
        if (what == "assets")
        {
            const auto kind = String(a, "kind", "staticmesh");
            Json q{{"kind", kind}, {"limit", limit}};
            if (Has(a, "query")) q["query"] = String(a, "query");
            const auto r = Call(c, "assets.search", q);
            const auto english = r.is_object() ? r.value("english", 0) : 0;
            return Ok(r, Count(r.value("assets", Json::array()).size(), "loaded " + kind + " asset") + (Has(a, "query") ? " matching \"" + String(a, "query") + "\"" : std::string()) +
                             (english ? " (" + std::to_string(english) + " by the English gloss of a French name, in gloss)" : std::string()) +
                             ". Only loaded packages are searched; load more with a map-changes load operation.");
        }
        if (what == "wiring")
        {
            std::string path;
            if (Has(a, "actor")) path = Resolve(c, Json::array({a.at("actor")})).at(0).at("path").get<std::string>();
            const auto rows = Call(c, "connections", {{"actor", path}});
            size_t unresolved = 0;
            for (const auto& row : rows) unresolved += !row.value("resolved", true);
            auto shown = Page(rows, limit, meta);
            return Ok({{"links", shown}, {"meta", meta}, {"unresolved", unresolved}},
                      Count(rows.size(), "link") + (path.empty() ? "" : " touching " + path) + ", " + std::to_string(unresolved) +
                      " unresolved (an Event no Tag answers, or a reference to a missing actor; the wiki: events).");
        }
        if (what == "spawns")
        {
            Json teams{{"spy", Json::array()}, {"merc", Json::array()}, {"other", Json::array()}};
            for (const auto& item : Call(c, "objective.actors"))
            {
                if (item.value("kind", std::string()) != "Player start") continue;
                const auto team = Team(item.value("team", std::string()));
                teams[team == "spy" || team == "merc" ? team : "other"].push_back(item);
            }
            return Ok(teams, std::to_string(teams["spy"].size()) + " spy and " + std::to_string(teams["merc"].size()) +
                                 " merc player starts. The wiki (spawn-points): PlayerStart TeamNumber 0 is Spy and 1 is Mercenary, with at least 3 per team so 2v2 and 3v1 matches can spawn; STriggerPlayerStart is switched by its Tag.");
        }
        if (what == "missions")
        {
            Json out{{"missions", Json::array()}, {"objectives", Json::array()}, {"triggers", Json::array()}};
            for (const auto& item : Call(c, "objective.actors"))
            {
                const auto kind = item.value("kind", std::string());
                if (kind == "Player start") continue;
                out[kind == "Mission" ? "missions" : kind == "Objective" ? "objectives" : "triggers"].push_back(item);
            }
            try { out["stages"] = Call(c, "stage.read"); } catch (const std::exception& e) { out["stagesError"] = e.what(); }
            return Ok(out, Count(out["missions"].size(), "mission") + ", " + Count(out["objectives"].size(), "objective") + ", " + Count(out["triggers"].size(), "objective device") +
                               ". The wiki (game-modes): Story needs an SMission with GameMode GM_Multi whose Objectives list each SObjective by exact name; each SObjective's Triggers list its SComputerObjectiveTrigger, SFlag or SBombTargetObjectiveTrigger by exact name.");
        }
        if (what == "security")
        {
            const auto items = Call(c, "security.actors");
            std::map<std::string, size_t> kinds;
            for (const auto& item : items) ++kinds[item.value("kind", std::string("?"))];
            Json counts = Json::object();
            for (const auto& [k, n] : kinds) counts[k] = n;
            return Ok({{"actors", Page(items, limit, meta)}, {"counts", counts}, {"meta", meta}},
                      Count(items.size(), "security actor") + ". The wiki (alarms): a detector sends its Event when it sees a player, and the SAlarm whose Tag matches goes off; SBombTargetObjectiveTrigger cannot be locked.");
        }
        if (what == "cameras")
        {
            Json cameras = Json::array();
            size_t first = 0;
            for (const auto& camera : Call(c, "camera.snapshot"))
            {
                cameras.push_back(WithoutSchema(camera, schema));
                first += Lower(camera.value("values", Json::object()).value("bFirstCam", std::string())) == "true";
            }
            return Ok({{"cameras", cameras}, {"firstCams", first}},
                      Count(cameras.size(), "CamNet camera") + ", " + std::to_string(first) +
                      " marked bFirstCam. Mercs need a camera network: at least one SCamNetwork, exactly one bFirstCam, NextCam/PrevCam closing the loop.");
        }
        if (what == "lights")
        {
            const auto lights = Call(c, "light.list");
            return Ok({{"lights", Page(lights, limit, meta)}, {"meta", meta}},
                      Count(lights.size(), "light") + ". The wiki (lighting): static lights use only LE_None, LE_Spotlight or LE_Sunlight.");
        }
        if (what == "stages")
        {
            const auto stages = Call(c, "stage.read");
            return Ok(stages, "Story sectors (scct.stages): zones of objectives that unlock in turn.");
        }
        if (what == "design")
        {
            auto items = DesignItems(Call(c, "design.scene", Json::object(), {}, false, 300000));
            size_t brushes = 0;
            for (const auto& item : items) brushes += item.contains("bounds");
            Json out{{"items", Page(items, limit, meta)}, {"meta", meta}, {"brushes", brushes}};
            try { out["builds"] = Call(c, "design.builds"); } catch (const std::exception&) {}
            return Ok(out, Count(items.size(), "actor") + " in the design view, " + Count(brushes, "brush", "brushes") + " (bounds in Unreal units; csg 1 adds, 2 subtracts).");
        }
        if (what == "ges")
        {
            Json args{{"max", limit}};
            for (const char* key : {"box", "kinds"}) if (Has(a, key)) args[key] = a.at(key);
            const auto ges = LiveGes(c, args);
            std::string text = GeSummary(ges);
            if (ges.value("source", std::string()) == "ge.scan") text += " index is the place in the map export, not an ID: match GEs across reads by hash.";
            return Ok(ges, text + " The wiki: geometric-events.");
        }
        if (what == "spec")
        {
            const auto sidecar = Call(c, "mcp.sidecar.get").value("sidecar", Json());
            if (sidecar.is_null()) return Ok({{"sidecar", nullptr}}, "This map has no level spec yet: level_build stores one when it applies a spec.");
            return Ok({{"sidecar", sidecar}}, "The level spec level_build last applied to this map (with its hash), which incremental builds diff against.");
        }
        // The editor's analyses, measured in the editor (scct://docs/ops):
        // the server repeats the numbers, it does not judge them.
        if (what == "stealth")
        {
            Json q = Json::object();
            if (Has(a, "options"))
                for (const char* key : {"thresholds", "patchSize", "source", "regions"})
                    if (Has(a.at("options"), key)) q[key] = a.at("options").at(key);
            for (const char* key : {"zone", "box"}) if (Has(a, key)) q[key] = a.at(key);
            if (Has(a, "limit")) q["maxPatches"] = limit;
            auto scan = Call(c, "lightshadow.scan", q, {}, false, 600000);
            const auto text = AnalysisReport::Stealth(scan);
            scan["next"] = Json::array({Next("map_validate", "Findings from these measurements: objectives with no dark approach, exposed routes and zones.", {{"include", {"stealth"}}})});
            return Ok(scan, text);
        }
        if (what == "reachability")
        {
            Json q = Json::object();
            if (Has(a, "team")) q["team"] = a.at("team");
            // Starts a run unless one is going on or done for the map as it is.
            auto status = Call(c, "reach.run", q);
            const auto text = AnalysisReport::Reach(status);
            if (!AnalysisReport::ReachDone(status))
            {
                auto again = q;
                again["what"] = "reachability";
                // The cells asked for come back once the run is done.
                for (const char* key : {"box", "limit"}) if (Has(a, key)) again[key] = a.at(key);
                status["next"] = Json::array({Next("map_query", "The fill goes on in the editor between calls: ask again in a few seconds.", again)});
            }
            else if (Has(a, "box") || Has(a, "limit"))
            {
                auto cells = q;
                if (Has(a, "box")) cells["box"] = a.at("box");
                cells["max"] = limit;
                status["cellList"] = Call(c, "reach.cells", cells);
            }
            return Ok(status, text);
        }
        if (what == "performance")
        {
            Json q{{"top", Has(a, "limit") ? std::min<size_t>(limit, 100) : size_t{10}}};
            for (const char* key : {"zone", "camera"}) if (Has(a, key)) q[key] = a.at(key);
            auto scan = Call(c, "renderbudget.scan", q, {}, false, 300000);
            const auto text = AnalysisReport::Performance(scan);
            scan["next"] = Json::array({Next("map_validate", "Findings from these measurements: zones over the guideline and heavy meshes.", {{"include", {"performance"}}})});
            return Ok(scan, text);
        }
        return Fail("Unknown what \"" + what + "\".");
    }

    // ------------------------------------------------------ view_screenshot
    ToolResult Screenshot(const Json& a, ToolContext& c)
    {
        const auto preset = String(a, "preset");
        Json q{{"viewport", String(a, "viewport", preset == "overview" ? "top" : "perspective")}, {"maxEdge", Integer(a, "maxEdge", 1024, 64, 2048)}};
        if (Has(a, "camera")) q["camera"] = a.at("camera");
        Json frame = Json::array();
        if (Has(a, "frame")) frame = Resolve(c, List(a, "frame"));
        if (!preset.empty() && preset != "overview")
        {
            const auto colon = preset.find(':');
            const auto kind = preset.substr(0, colon), value = colon == std::string::npos ? std::string() : Lower(preset.substr(colon + 1));
            const auto items = Call(c, "objective.actors");
            for (const auto& item : items)
            {
                bool take = false;
                if (kind == "spawn") take = item.value("kind", std::string()) == "Player start" && Team(item.value("team", std::string())) == value;
                else if (kind == "objective")
                    take = item.value("kind", std::string()) != "Player start" && (Lower(item.value("name", std::string())) == value || Lower(item.value("tag", std::string())) == value ||
                                                                                    Lower(item.value("path", std::string())) == value || Lower(LastSegment(item.value("path", std::string()))) == value);
                else return Fail("preset is overview, spawn:spy, spawn:merc or objective:<name, Tag or path>.");
                if (take) frame.push_back(Identity(item));
            }
            if (frame.empty()) return Fail("Nothing in the map matches preset " + preset + ".");
        }
        if (!frame.empty()) q["frame"] = frame;
        const auto overlay = Strings(a, "overlay");
        for (const auto& o : overlay)
            if (o != "ges") return Fail("overlay takes \"ges\" (the map's geometric events, drawn with kind labels).");
        const auto shot = Call(c, "view.screenshot", q, {}, false, 120000);
        ToolResult r;
        r.structured = {{"viewport", shot.value("viewport", q.at("viewport"))}, {"width", shot.value("width", 0)}, {"height", shot.value("height", 0)},
                        {"framed", frame.size()}, {"preset", preset}};
        if (shot.contains("camera")) r.structured["camera"] = shot.at("camera");
        auto png = shot.value("png", std::string());
        std::string drawn;
        if (!overlay.empty())
        {
#ifdef RE_MCP_RENDER
            try
            {
                // Every GE: the camera decides which show.
                const auto ges = LiveGes(c, {{"max", static_cast<long long>(GeScan::kMaxGes)}}, false);
                Json stats;
                png = Bridge::Base64(Overlay::DrawGesPng(Bridge::Unbase64(png), shot, ges.value("ges", Json::array()), stats));
                stats["source"] = ges.value("source", std::string());
                stats["total"] = ges.value("total", size_t{0});
                r.structured["overlay"] = stats;
                drawn = ", with " + Count(stats.value("drawn", size_t{0}), "GE") + " of the map's " + std::to_string(ges.value("total", size_t{0})) + " drawn";
            }
            catch (const Bridge::Error& e)
            {
                if (e.code == Bridge::Code::NotConnected || e.code == Bridge::Code::Busy || e.code == Bridge::Code::Timeout) throw;
                r.structured["overlayError"] = e.what();
            }
            catch (const std::exception& e) { r.structured["overlayError"] = e.what(); }
#else
            r.structured["overlayError"] = "This build has no renderer (PlanRender.h), so nothing is drawn on the picture.";
#endif
            if (r.structured.contains("overlayError")) drawn = " (no GEs drawn: " + r.structured.at("overlayError").get<std::string>() + ")";
        }
        r.content.push_back(TextContent("Screenshot of the " + r.structured.at("viewport").get<std::string>() + " viewport, " + std::to_string(shot.value("width", 0)) + "x" +
                                        std::to_string(shot.value("height", 0)) + (frame.empty() ? "" : ", framing " + Count(frame.size(), "actor")) + drawn + "."));
        r.content.push_back(ImageContent(png, shot.value("mimeType", std::string("image/png"))));
        return r;
    }

    // ---------------------------------------------------------- plan_render
    // Every GE of the live map as a plan line (kind ge-<ledge|hoh|...>), and
    // what was drawn in scene.geScan; a failed read only notes why.
    void AddGes(ToolContext& c, Json& scene)
    {
        try
        {
            const auto ges = LiveGes(c, {{"max", static_cast<long long>(GeScan::kMaxGes)}}, false);
            size_t drawn = 0;
            for (const auto& ge : ges.value("ges", Json::array()))
            {
                const auto& points = ge.value("points", Json::array());
                if (!points.is_array() || points.size() < 2) continue;
                const auto* kind = Ge::Find(ge.value("kind", std::string()));
                scene["lines"].push_back({{"from", points[0]}, {"to", points[1]}, {"kind", std::string("ge-") + (kind ? kind->spec : "other")}});
                ++drawn;
            }
            scene["geScan"] = {{"source", ges.value("source", std::string())}, {"total", ges.value("total", size_t{0})}, {"drawn", drawn}};
        }
        catch (const Bridge::Error& e)
        {
            if (e.code == Bridge::Code::NotConnected || e.code == Bridge::Code::Busy || e.code == Bridge::Code::Timeout) throw;
            scene["geScan"] = {{"error", e.what()}};
        }
        catch (const std::exception& e) { scene["geScan"] = {{"error", e.what()}}; }
    }
#ifdef RE_MCP_RENDER
    // The live map as a render scene: design.scene's brushes and actors, with
    // every actor's TeamNumber (team colours), LocationName (zone labels), Tag
    // and Event (wiring lines) from actors.query (PlanRender.h SceneFromLive).
    Json LiveScene(ToolContext& c)
    {
        const auto design = Call(c, "design.scene", Json::object(), {}, false, 300000);
        Json actors = Json::array();
        try
        {
            Json meta;
            actors = AllActors(c, {{"fields", {"TeamNumber", "LocationName"}}}, 40000, meta);
        }
        catch (const Bridge::Error& e)
        {
            if (e.code == Bridge::Code::NotConnected || e.code == Bridge::Code::Busy) throw;
        }
        catch (const std::exception&) {}
        auto scene = Render::SceneFromLive(design, {{"actors", actors}});
        AddGes(c, scene);
        return scene;
    }
#else
    std::string ActorKind(const std::string& cls, const std::string& team)
    {
        const auto c = Lower(cls);
        if (c.find("playerstart") != std::string::npos) return team == "0" ? "spawn_spy" : team == "1" ? "spawn_merc" : "spawn";
        if (c.find("camnetwork") != std::string::npos) return "camnet";
        if (c.find("objectivetrigger") != std::string::npos || c.find("sobjective") != std::string::npos || c.find("sflag") != std::string::npos || c.find("sdisk") != std::string::npos) return "objective";
        if (c.find("mission") != std::string::npos) return "mission";
        if (c.find("alarm") != std::string::npos || c.find("laser") != std::string::npos || c.find("camera") != std::string::npos || c.find("detector") != std::string::npos ||
            c.find("mine") != std::string::npos || c.find("motion") != std::string::npos)
            return "security";
        if (c.find("light") != std::string::npos) return "light";
        if (c.find("mover") != std::string::npos || c.find("slift") != std::string::npos) return "mover";
        if (c.find("sound") != std::string::npos) return "sound";
        if (c.find("staticmesh") != std::string::npos) return "mesh";
        return "actor";
    }
    // The live map as a render scene (PlanRender.h): brushes as pieces with
    // their bounds, everything else as actors.
    Json LiveScene(ToolContext& c)
    {
        Json scene{{"pieces", Json::array()}, {"actors", Json::array()}, {"lines", Json::array()}, {"labels", Json::array()}};
        std::map<std::string, std::string> teams;
        try
        {
            Json meta;
            for (const auto& start : AllActors(c, {{"classes", {"Engine.PlayerStart"}}, {"fields", {"TeamNumber"}}}, 5000, meta))
                teams[Lower(start.value("path", std::string()))] = start.value("values", Json::object()).value("TeamNumber", std::string());
        }
        catch (const std::exception&) {}
        for (const auto& item : Call(c, "design.scene", Json::object(), {}, false, 300000))
        {
            const auto path = item.value("path", std::string()), cls = item.value("class", std::string());
            if (item.contains("edges"))
            {
                const auto bounds = Bounds(item.at("edges"));
                if (bounds.is_null()) continue;
                const int csg = item.value("csg", 0);
                const std::string kind = item.value("portal", false) ? "portal" : item.value("volume", false) ? "volume" : item.value("mover", false) ? "mover" : csg == 2 ? "subtract" : "add";
                scene["pieces"].push_back({{"id", path}, {"kind", kind}, {"cls", cls}, {"box", bounds}, {"yaw", 0}});
                continue;
            }
            const auto team = teams.count(Lower(path)) ? teams[Lower(path)] : std::string();
            scene["actors"].push_back({{"id", path}, {"cls", cls}, {"position", item.value("position", Json::array({0, 0, 0}))}, {"kind", ActorKind(cls, team)}});
        }
        AddGes(c, scene);
        return scene;
    }
#endif

    ToolResult RenderPlan(const Json& a, ToolContext& c)
    {
        Json scene, diagnostics = Json::array();
        std::string source = "live map";
        if (Has(a, "spec") || Has(a, "path"))
        {
#ifdef RE_MCP_SPEC
            std::string from;
            const auto spec = LoadSpec(a, c, from, EmbeddedFiles());
            try
            {
                Spec::CompileOptions options;
                options.build = false;
                options.screenshot = false;
                const auto compiled = Spec::Compile(spec, options);
                scene = compiled.render;
#ifdef RE_MCP_RENDER
                // Compiled.render draws geometry.brushes; one that does not gets
                // them from the renderer.
                std::set<std::string> drawn;
                for (const auto& p : scene.value("pieces", Json::array())) drawn.insert(Lower(p.value("id", std::string())));
                bool missing = false;
                if (spec.contains("geometry") && spec.at("geometry").is_object())
                    for (const auto& b : spec.at("geometry").value("brushes", Json::array())) missing = missing || (b.is_object() && !drawn.count(Lower(b.value("id", std::string()))));
                if (missing) Render::AddBrushes(scene, spec);
#endif
                for (const auto& d : compiled.diagnostics)
                    diagnostics.push_back({{"severity", d.severity}, {"rule", d.rule}, {"pointer", d.pointer}, {"message", d.message}, {"wikiPage", d.wikiPage}});
            }
            catch (const Spec::SpecError& e) { return Fail(std::string("The spec does not parse: ") + e.what(), {{"pointer", e.pointer}}); }
            source = from == "spec" ? std::string("spec") : "spec " + from;
#else
            return Fail("This build has no level-spec compiler (LevelSpecCompiler.h), so plan_render can only draw the live map: omit spec.");
#endif
        }
        else scene = LiveScene(c);
        size_t errors = 0;
        for (const auto& d : diagnostics) errors += d.value("severity", std::string()) == "error";
        const auto pieces = scene.value("pieces", Json::array()).size(), actors = scene.value("actors", Json::array()).size();
        ToolResult r;
        r.structured = {{"source", source}, {"pieces", pieces}, {"actors", actors}, {"diagnostics", diagnostics}};
        std::string ges;
        if (scene.contains("geScan"))
        {
            r.structured["ges"] = scene.at("geScan");
            ges = scene.at("geScan").contains("error") ? ", GEs not read: " + scene.at("geScan").value("error", std::string())
                                                       : ", " + Count(scene.at("geScan").value("drawn", size_t{0}), "GE");
            scene.erase("geScan");
        }
        std::string text = "Top-down plan of the " + source + " (" + Count(pieces, "piece") + ", " + Count(actors, "actor") + ges + "; north is up, east right).";
        if (!diagnostics.empty()) text += " " + Count(diagnostics.size(), "diagnostic") + ", " + Count(errors, "error") + ": see diagnostics.";
#ifdef RE_MCP_RENDER
        Json options = Object(a, "options");
        if (Has(a, "maxEdge")) options["maxEdge"] = Integer(a, "maxEdge", 1024, 64, 4096);
        const auto png = Render::PlanPng(scene, options);
        r.structured["bytes"] = png.size();
        r.content.push_back(TextContent(text));
        r.content.push_back(ImageContent(Bridge::Base64(png)));
#else
        // Without the renderer the scene itself still shows the layout.
        r.structured["scene"] = scene;
        r.content.push_back(TextContent(text + " This build has no PNG renderer (PlanRender.h); the scene is in structured content.\n\n" +
                                        r.structured.dump(1, ' ', false, Json::error_handler_t::replace)));
#endif
        return r;
    }
}

Json Tools::MapSummary(ToolContext& c)
{
    const auto state = Call(c, "editor.state");
    if (!state.value("open", true)) return {{"open", false}, {"state", state}};
    Json warnings = Json::array();
    Json summary{{"open", true}};
    summary["map"] = {{"file", state.value("mapFile", std::string())}, {"key", state.value("mapKey", std::string())}, {"authoring", state.value("map", std::string())},
                      {"dirty", state.value("dirty", false)}, {"level", state.value("level", Json())}, {"generation", state.value("generation", Json())},
                      {"revision", state.value("revision", Json())}, {"geometryBuilds", state.value("geometryBuilds", Json())},
                      {"canUndo", state.value("canUndo", false)}, {"canRedo", state.value("canRedo", false)}};
    Json actors{{"total", 0}, {"classes", Json::object()}};
    try
    {
        Json meta = Json::object();
        const auto all = AllActors(c, Json::object(), 40000, meta);
        std::map<std::string, size_t> classes;
        for (const auto& item : all) ++classes[item.value("class", std::string("?"))];
        std::vector<std::pair<std::string, size_t>> sorted(classes.begin(), classes.end());
        std::stable_sort(sorted.begin(), sorted.end(), [](const auto& x, const auto& y) { return x.second > y.second; });
        size_t other = 0;
        for (size_t i = 0; i < sorted.size(); ++i)
            if (i < 40) actors["classes"][sorted[i].first] = sorted[i].second;
            else other += sorted[i].second;
        if (other) actors["classes"]["(other classes)"] = other;
        actors["total"] = meta.value("total", all.size());
    }
    catch (const std::exception& e) { warnings.push_back(std::string("actors.query: ") + e.what()); }
    summary["actors"] = actors;
    Json spawns{{"spy", 0}, {"merc", 0}, {"other", 0}};
    Json story{{"missions", Json::array()}, {"objectives", 0}, {"devices", Json::object()}};
    try
    {
        for (const auto& item : Call(c, "objective.actors"))
        {
            const auto kind = item.value("kind", std::string());
            if (kind == "Player start")
            {
                const auto team = Team(item.value("team", std::string()));
                spawns[team == "spy" || team == "merc" ? team : "other"] = spawns[team == "spy" || team == "merc" ? team : "other"].get<int>() + 1;
            }
            else if (kind == "Mission")
                story["missions"].push_back({{"path", item.value("path", std::string())}, {"name", item.value("name", std::string())}, {"tag", item.value("tag", std::string())},
                                             {"objectives", item.value("objectives", Json::array()).size()}, {"minimum", item.value("minimum", 0)}});
            else if (kind == "Objective") story["objectives"] = story["objectives"].get<int>() + 1;
            else story["devices"][kind] = story["devices"].value(kind, 0) + 1;
        }
    }
    catch (const std::exception& e) { warnings.push_back(std::string("objective.actors: ") + e.what()); }
    summary["spawns"] = spawns;
    summary["story"] = story;
    Json security = Json::object();
    try { for (const auto& item : Call(c, "security.actors")) { const auto kind = item.value("kind", std::string("?")); security[kind] = security.value(kind, 0) + 1; } }
    catch (const std::exception& e) { warnings.push_back(std::string("security.actors: ") + e.what()); }
    summary["security"] = security;
    Json cameras{{"count", 0}, {"firstCams", 0}};
    try
    {
        const auto snapshot = Call(c, "camera.snapshot");
        cameras["count"] = snapshot.size();
        int first = 0;
        for (const auto& camera : snapshot) first += Lower(camera.value("values", Json::object()).value("bFirstCam", std::string())) == "true";
        cameras["firstCams"] = first;
    }
    catch (const std::exception& e) { warnings.push_back(std::string("camera.snapshot: ") + e.what()); }
    summary["cameras"] = cameras;
    // Quick pointers only; map_validate runs the wiki's rules properly.
    Json notes = Json::array();
    if (spawns["spy"].get<int>() < 3 || spawns["merc"].get<int>() < 3) notes.push_back("Fewer than 3 player starts for a team (wiki: spawn-points asks for at least 3 each).");
    if (story["missions"].empty()) notes.push_back("No SMission: Story mode cannot be played (wiki: game-modes).");
    if (cameras["count"].get<int>() == 0) notes.push_back("No SCamNetwork camera: Mercs need a camera network (map_validate checks the CamNet rules).");
    summary["notes"] = notes;
    summary["warnings"] = warnings;
    summary["next"] = Json::array({Next("map_validate", "Check every wiki rule, with fixes.", {{"profile", "draft"}})});
    return summary;
}

void RegisterQueryTools(Registry& registry)
{
    {
        Tool t;
        t.name = "map_query";
        t.title = "Read the map";
        t.description =
            "Reads the open map. what:\n"
            "- summary: file, unsaved state, revision, actors by class, spawns per team, missions, objectives, security, cameras, notes.\n"
            "- actors: live actors by classes (IsA, any of), tags, names, near {at, radius}, box {min, max}, selected; fields [names] or \"all\" adds their "
            "values; paged by limit (default 200) and cursor (the last result's next).\n"
            "- actor: one actor (path, name or {path, class}) with its editable values and links (includeSchema adds the schema): the before that actors_edit "
            "and map-changes updates must match.\n"
            "- level (Level Properties), mapsettings (Map Settings and the <Map>-i file), object (path: a loaded non-actor object), schema "
            "(classes' property schemas and writability), assets (loaded assets of kind; query matches the path or its English), wiring (Tag/Event links, unresolved too), "
            "spawns, missions, security, cameras, lights, stages (story sectors), design (blockout brushes with bounds), ges (every GE: box, kinds), spec (the level spec last applied).\n"
            "- recovery: map_recover's Recovery Report of the open map or file (a recovered map or its Recovery.txt; offline): categories (what to do), "
            "rows by category, limit (200), offset.\n"
            "- stealth (lit floor by zone, largest regions; zone, box, limit, options), reachability (where teams walk; call again until done; team, box, "
            "limit), performance (Render Budget by zone; zone, camera, limit): editor measurements, scct://docs/tool-reference#map_query.\n"
            "- brush: one brush's polygons (name, space).";
        t.inputSchema = S::Input(
            {{"what", {{"type", "string"}, {"enum", {"summary", "actors", "actor", "level", "mapsettings", "object", "schema", "assets", "wiring", "spawns", "missions", "security",
                                                      "cameras", "lights", "stages", "design", "ges", "spec", "brush", "recovery", "stealth", "reachability", "performance"}}}},
             {"name", {{"type", "string"}}},
             {"space", {{"enum", {"world", "local"}}}},
             {"classes", S::Array({{"type", "string"}}, "actors: class names or paths (IsA). schema: the classes.")},
             {"tags", {{"type", "array"}, {"items", {{"type", "string"}}}}},
             {"names", {{"type", "array"}, {"items", {{"type", "string"}}}}},
             {"near", S::Object({{"at", S::Vector3({})}, {"radius", {{"type", "number"}}}}, {"at", "radius"})},
             {"box", S::Object({{"min", S::Vector3({})}, {"max", S::Vector3({})}}, {"min", "max"})},
             {"kinds", {{"type", "array"}}},
             {"selected", {{"type", "boolean"}}},
             {"fields", {{"anyOf", Json::array({{{"type", "array"}, {"items", {{"type", "string"}}}}, {{"type", "string"}, {"enum", {"all"}}}})}}},
             {"limit", S::Integer("Most items to return.", 1, 5000)},
             {"cursor", {{"type", "integer"}, {"minimum", 0}}},
             {"actor", S::Actor("actor, wiring: the actor.")},
             {"path", {{"type", "string"}}},
             {"includeSchema", {{"type", "boolean"}}},
             {"kind", S::Enum({"staticmesh", "material", "texture", "sound", "class"}, "assets: default staticmesh.")},
             {"query", S::String("assets: text in the path, or English words.")},
             {"file", S::String("recovery: the map or Recovery.txt.")},
             {"category", {{"anyOf", Json::array({{{"type", "string"}}, {{"type", "array"}, {"items", {{"type", "string"}}}}})}}},
             {"offset", {{"type", "integer"}, {"minimum", 0}}},
             {"zone", {{"type", {"integer", "string"}}}},
             {"team", {{"enum", {"spy", "merc", "both"}}}},
             {"camera", {{"type", {"boolean", "object"}}}},
             {"options", {{"type", "object"}}}},
            {"what"});
        t.readOnly = true;
        t.idempotent = true;
        t.run = [](const Json& a, ToolContext& c) { return Guarded([&] { return Query(a, c); }); };
        registry.Add(std::move(t));
    }
    {
        Tool t;
        t.name = "view_screenshot";
        t.title = "Screenshot a viewport";
        t.description =
            "A PNG of an editor viewport, returned as an image. viewport perspective (default) or top; maxEdge caps the longer side. "
            "camera {location, rotation} places the viewport camera for the shot; frame [actors] points it at those actors; presets: "
            "overview (the top view), spawn:spy, spawn:merc (that team's player starts), objective:<name, Tag or path> (an objective and its devices). The "
            "camera is put back afterwards. overlay [\"ges\"] draws every GE with kind labels. Needs the editor window restored, not minimised.";
        t.inputSchema = S::Input({{"viewport", S::Enum({"perspective", "top"}, "Default perspective (top for overview).")},
                                  {"maxEdge", S::Integer("Longer side in pixels. Default 1024.", 64, 2048)},
                                  {"camera", S::Object({{"location", S::Vector3({})}, {"rotation", S::Vector3("Pitch, yaw, roll: 65536 per turn.")}})},
                                  {"frame", S::Array(S::Actor({}), "Actors to frame.", 2000)},
                                  {"preset", S::String("overview, spawn:spy, spawn:merc or objective:<name>.")},
                                  {"overlay", {{"type", "array"}, {"items", {{"enum", {"ges"}}}}}}});
        t.readOnly = true;
        t.run = [](const Json& a, ToolContext& c) { return Guarded([&] { return Screenshot(a, c); }); };
        registry.Add(std::move(t));
    }
    {
        Tool t;
        t.name = "plan_render";
        t.title = "Draw a top-down plan";
        t.description =
            "A top-down PNG plan, north up: of a scct.level-spec (spec, or path to a .level.json or scct://examples/<name>; works offline: its pieces, polygon "
            "brushes and volumes, actors, wiring and zones) or of the live map (neither: brushes as their outlines, spawns in team colours, objectives, cameras, "
            "security, lights, Event links, zone names and every GE). Check a spec against its sources before level_build, and the built map "
            "against the spec. A spec's compiler diagnostics come back too.";
        t.inputSchema = S::Input({{"spec", S::Free("A scct.level-spec document to draw (scct://schema/level-spec). Omit spec and path to draw the live map.")},
                                  {"path", S::String("Instead of spec: a .level.json file on this machine (absolute, or relative to the work directory), or scct://examples/<name>.")},
                                  {"maxEdge", S::Integer("Longer side in pixels, 64-4096. Default 1024.", 64, 4096)},
                                  {"options", S::Free("Renderer options: storey (an id: draw that storey only), labels, grid, legend, actorLabels, cones (camera and laser cones), title.")}});
        t.readOnly = true;
        t.idempotent = true;
        t.run = [](const Json& a, ToolContext& c) { return Guarded([&] { return RenderPlan(a, c); }); };
        registry.Add(std::move(t));
    }
}
}
