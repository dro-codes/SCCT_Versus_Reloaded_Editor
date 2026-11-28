#pragma once
// The pure part of the bridge's analysis ops (McpLifecycle.cpp registers
// them; the native reads stay with each tool): lightshadow.scan's band areas
// per zone, its connected regions, the floor near points and along straight
// routes, and patch samples (LightShadowMap.cpp); reach.status and
// reach.cells (Reachability.cpp); renderbudget.scan's zones against the
// guidelines, hotspots and meshes by cost (RenderBudget.cpp). Requests are
// read here, so a bad argument is refused as invalid before any work, and
// every list a reply carries is capped and says when it was cut: the editor
// is a 32-bit process. Engine-free; tests/McpAnalysisModelTests.cpp.
#include "McpBridgeModel.h"
#include "LightShadowModel.h"
#include "ReachabilityModel.h"
#include "RenderBudgetModel.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <deque>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

namespace Mcp::Analysis
{
    using Json = Workflow::Json;
    using Point3 = std::array<double, 3>;

    [[noreturn]] inline void Invalid(const std::string& message) { throw Bridge::Error(Bridge::Code::Invalid, message); }
    // Numbers as a reply shows them: to a tenth, or whole.
    inline double Tenth(double value) { return std::isfinite(value) ? std::round(value * 10) / 10 : 0; }
    inline double Whole(double value) { return std::isfinite(value) ? std::round(value) : 0; }
    inline Json PointJson(double x, double y, double z) { return Json::array({Tenth(x), Tenth(y), Tenth(z)}); }
    inline double Percent(size_t part, size_t whole) { return whole ? std::round(1000.0 * static_cast<double>(part) / static_cast<double>(whole)) / 10 : 0; }
    inline std::string Fold(std::string text)
    {
        for (auto& c : text) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        return text;
    }

    // ------------------------------------------------------------ requests

    inline bool Given(const Json& q, const char* key) { return q.is_object() && q.contains(key) && !q.at(key).is_null(); }
    // A whole number in a range, or the fallback when the key is absent.
    inline int Integer(const Json& q, const char* key, int fallback, int lo, int hi)
    {
        if (!Given(q, key)) return fallback;
        const auto& value = q.at(key);
        const double number = value.is_number() ? value.get<double>() : NAN;
        if (!std::isfinite(number) || number != std::floor(number) || number < lo || number > hi)
            Invalid(std::string(key) + " is a whole number from " + std::to_string(lo) + " to " + std::to_string(hi) + ".");
        return static_cast<int>(number);
    }
    inline Point3 ReadPoint(const Json& value, const std::string& what)
    {
        Point3 p{};
        if (!value.is_array() || value.size() != 3) Invalid(what + " is [x, y, z].");
        for (size_t k = 0; k < 3; ++k)
        {
            if (!value[k].is_number()) Invalid(what + " is [x, y, z].");
            p[k] = value[k].get<double>();
            if (!std::isfinite(p[k]) || std::abs(p[k]) > 1e6) Invalid(what + " is [x, y, z] inside the world.");
        }
        return p;
    }

    // box {min, max}: corners in either order.
    struct Box
    {
        bool set = false;
        Point3 lo{}, hi{};
        bool Inside(double x, double y, double z) const
        {
            return !set || (x >= lo[0] && x <= hi[0] && y >= lo[1] && y <= hi[1] && z >= lo[2] && z <= hi[2]);
        }
    };
    inline Box ReadBox(const Json& q)
    {
        Box box;
        if (!Given(q, "box")) return box;
        const auto& b = q.at("box");
        if (!b.is_object() || !b.contains("min") || !b.contains("max")) Invalid("box is {min: [x, y, z], max: [x, y, z]}.");
        const auto a = ReadPoint(b.at("min"), "box.min"), c = ReadPoint(b.at("max"), "box.max");
        for (size_t k = 0; k < 3; ++k) { box.lo[k] = (std::min)(a[k], c[k]); box.hi[k] = (std::max)(a[k], c[k]); }
        box.set = true;
        return box;
    }

    // zone: a zone number, or its name (the ZoneInfo's Tag or object name), any case.
    struct ZoneFilter
    {
        bool set = false;
        int number = -1;
        std::string name;
        bool Matches(int zone, const std::string& zoneName) const
        {
            return !set || (number >= 0 ? zone == number : Fold(zoneName) == name);
        }
    };
    inline ZoneFilter ReadZone(const Json& q)
    {
        ZoneFilter zone;
        if (!Given(q, "zone")) return zone;
        const auto& z = q.at("zone");
        zone.set = true;
        if (z.is_number_integer() && z.get<long long>() >= 0 && z.get<long long>() < 256) zone.number = z.get<int>();
        else if (z.is_string() && !z.get<std::string>().empty()) zone.name = Fold(z.get<std::string>());
        else Invalid("zone is a zone number (0-255) or a zone's name.");
        return zone;
    }
    // The zone a filter names must exist: the refusal lists the ones that do.
    inline void CheckZone(const ZoneFilter& zone, const std::map<int, std::string>& names)
    {
        if (!zone.set) return;
        std::string known;
        for (const auto& [number, name] : names)
        {
            if (zone.Matches(number, name)) return;
            if (known.size() < 600) known += (known.empty() ? "" : ", ") + std::to_string(number) + " " + name;
        }
        Invalid("The map has no zone " + (zone.number >= 0 ? std::to_string(zone.number) : "\"" + zone.name + "\"") + (known.empty() ? "." : "; its zones are " + known + "."));
    }

    // team: spy, merc or both (the default), as a mask: 1 spies, 2 mercs.
    inline unsigned ReadTeams(const Json& q, unsigned fallback = 3)
    {
        if (!Given(q, "team")) return fallback;
        const auto& t = q.at("team");
        const auto text = t.is_string() ? Fold(t.get<std::string>()) : t.is_number_integer() ? std::to_string(t.get<long long>()) : std::string();
        if (text == "spy" || text == "spies" || text == "0") return 1;
        if (text == "merc" || text == "mercs" || text == "1") return 2;
        if (text == "both") return 3;
        Invalid("team is spy, merc or both.");
    }
    inline const char* TeamsName(unsigned teams) { return teams == 3 ? "both" : teams == 1 ? "spies" : teams == 2 ? "mercs" : "none"; }

    // ------------------------------------------------- lightshadow.scan

    namespace LS = LightShadow;
    inline const char* BandKey(LS::Band band) { return band == LS::Band::Hidden ? "hidden" : band == LS::Band::Partial ? "partial" : "exposed"; }
    inline const char* SourceKey(LS::Source source) { return source == LS::Source::Lights ? "lights" : source == LS::Source::Baked ? "baked" : "combined"; }

    // How far below and above a point (or the straight line of a route) a
    // patch of floor may be and still count as its floor: an actor's location
    // is its middle, so its floor is below it, and a storey above is not.
    constexpr double kFloorBelow = 256, kFloorAbove = 64;
    constexpr size_t kMaxProbes = 64, kMaxSamples = 5000, kMaxRegions = 20;

    struct Probe { std::string id; Point3 at{}; double radius = 1024; };
    struct Route { std::string id; Point3 from{}, to{}; double width = 0; };
    struct ScanRequest
    {
        LS::Settings settings;   // the user's [LightShadowMap] with the request's changes
        Box box;
        ZoneFilter zone;
        size_t maxPatches = 0, regions = 5;
        std::vector<Probe> points;
        std::vector<Route> routes;
    };
    // {zone?, box?, maxPatches?, regions?, thresholds? {hiddenBelow,
    // exposedFrom}, patchSize?, source?, points?, routes?} over the user's
    // settings (base).
    inline ScanRequest ReadScan(const Json& q, LS::Settings base)
    {
        if (!q.is_object()) Invalid("lightshadow.scan takes an object of arguments.");
        ScanRequest r;
        r.settings = base;
        if (Given(q, "thresholds"))
        {
            const auto& t = q.at("thresholds");
            if (!t.is_object()) Invalid("thresholds is {hiddenBelow, exposedFrom}: brightness 0-255.");
            r.settings.hiddenBelow = Integer(t, "hiddenBelow", base.hiddenBelow, 1, 254);
            r.settings.exposedFrom = Integer(t, "exposedFrom", base.exposedFrom, 2, 255);
            if (r.settings.exposedFrom <= r.settings.hiddenBelow)
                Invalid("thresholds.exposedFrom (" + std::to_string(r.settings.exposedFrom) + ") must be above hiddenBelow (" + std::to_string(r.settings.hiddenBelow) + ").");
        }
        r.settings.cell = Integer(q, "patchSize", base.cell, 16, 512);
        if (Given(q, "source"))
        {
            const auto source = q.at("source").is_string() ? Fold(q.at("source").get<std::string>()) : std::string();
            if (source == "combined") r.settings.source = LS::Source::Combined;
            else if (source == "lights") r.settings.source = LS::Source::Lights;
            else if (source == "baked") r.settings.source = LS::Source::Baked;
            else Invalid("source is combined (the brighter of baked lighting and in-game lights), lights or baked.");
        }
        r.settings = LS::Clamp(r.settings);
        r.box = ReadBox(q);
        r.zone = ReadZone(q);
        r.maxPatches = static_cast<size_t>(Integer(q, "maxPatches", 0, 0, static_cast<int>(kMaxSamples)));
        r.regions = static_cast<size_t>(Integer(q, "regions", 5, 0, static_cast<int>(kMaxRegions)));
        auto list = [&](const char* key) -> Json
        {
            if (!Given(q, key)) return Json::array();
            const auto& value = q.at(key);
            if (!value.is_array() || value.size() > kMaxProbes) Invalid(std::string(key) + " is a list of at most " + std::to_string(kMaxProbes) + ".");
            return value;
        };
        auto id = [](const Json& item, size_t index)
        {
            return item.contains("id") && item.at("id").is_string() ? item.at("id").get<std::string>() : std::to_string(index);
        };
        const auto points = list("points");
        for (size_t i = 0; i < points.size(); ++i)
        {
            const auto& p = points[i];
            if (!p.is_object() || !p.contains("at")) Invalid("points[" + std::to_string(i) + "] is {id?, at: [x, y, z], radius?}.");
            r.points.push_back({id(p, i), ReadPoint(p.at("at"), "points[" + std::to_string(i) + "].at"), static_cast<double>(Integer(p, "radius", 1024, 32, 16384))});
        }
        const auto routes = list("routes");
        for (size_t i = 0; i < routes.size(); ++i)
        {
            const auto& p = routes[i];
            if (!p.is_object() || !p.contains("from") || !p.contains("to")) Invalid("routes[" + std::to_string(i) + "] is {id?, from: [x, y, z], to: [x, y, z], width?}.");
            const auto at = "routes[" + std::to_string(i) + "]";
            r.routes.push_back({id(p, i), ReadPoint(p.at("from"), at + ".from"), ReadPoint(p.at("to"), at + ".to"),
                                static_cast<double>(Integer(p, "width", 2 * r.settings.cell, 16, 2048))});
        }
        return r;
    }
    // Patches sampled with these settings are the same patches: thresholds
    // and source only band them again.
    inline bool SameSampling(const LS::Settings& a, const LS::Settings& b)
    {
        return a.cell == b.cell && a.chest == b.chest && a.meshShadows == b.meshShadows && a.meshFloors == b.meshFloors && a.spotCones == b.spotCones;
    }
    // With a box, only the floors that reach into it (grown by margin) are
    // sampled and lit: the work, and the patches held, shrink with it.
    inline void KeepFloors(LS::Scene& scene, const Box& box, double margin)
    {
        if (!box.set) return;
        scene.floors.erase(std::remove_if(scene.floors.begin(), scene.floors.end(), [&](const LS::Floor& f)
        {
            const double lo[3] = {(std::min)({f.a.x, f.b.x, f.c.x}), (std::min)({f.a.y, f.b.y, f.c.y}), (std::min)({f.a.z, f.b.z, f.c.z})};
            const double hi[3] = {(std::max)({f.a.x, f.b.x, f.c.x}), (std::max)({f.a.y, f.b.y, f.c.y}), (std::max)({f.a.z, f.b.z, f.c.z})};
            for (int k = 0; k < 3; ++k)
                if (hi[k] < box.lo[static_cast<size_t>(k)] - margin || lo[k] > box.hi[static_cast<size_t>(k)] + margin) return true;
            return false;
        }), scene.floors.end());
    }
    // Where each patch's zone is looked up: a little above its floor, in the
    // space players stand in rather than on the floor's plane.
    inline Point3 ZoneProbe(const LS::Cell& cell) { return {cell.at.x, cell.at.y, cell.at.z + 32}; }

    // Connected patches of one band: neighbours share a side of the patch
    // grid and are no further apart in height than a walkable slope rises
    // across one patch.
    struct Region
    {
        LS::Band band = LS::Band::Hidden;
        size_t patches = 0;
        Point3 sum{}, lo{}, hi{};
        int zone = -1;
    };
    inline std::vector<Region> Regions(const std::vector<LS::Cell>& cells, const std::vector<size_t>& kept, double size, LS::Band band, const std::vector<int>* zoneOf = nullptr)
    {
        std::vector<Region> out;
        if (!(size > 0)) return out;
        auto key = [&](const LS::Cell& c) { return std::make_pair(static_cast<long long>(std::floor(c.at.x / size)), static_cast<long long>(std::floor(c.at.y / size))); };
        auto pack = [](long long x, long long y) { return (x << 32) ^ (y & 0xffffffffLL); };
        std::unordered_map<long long, std::vector<size_t>> grid;
        for (size_t i : kept)
            if (i < cells.size() && cells[i].band == band) { const auto k = key(cells[i]); grid[pack(k.first, k.second)].push_back(i); }
        const double rise = size * 1.05 + 2;
        std::vector<char> seen(cells.size(), 0);
        for (size_t start : kept)
        {
            if (start >= cells.size() || cells[start].band != band || seen[start]) continue;
            Region region;
            region.band = band;
            std::map<int, size_t> zones;
            std::deque<size_t> queue{start};
            seen[start] = 1;
            bool first = true;
            while (!queue.empty())
            {
                const size_t i = queue.front();
                queue.pop_front();
                const auto& c = cells[i];
                const Point3 at{c.at.x, c.at.y, c.at.z};
                ++region.patches;
                for (size_t k = 0; k < 3; ++k)
                {
                    region.sum[k] += at[k];
                    region.lo[k] = first ? at[k] : (std::min)(region.lo[k], at[k]);
                    region.hi[k] = first ? at[k] : (std::max)(region.hi[k], at[k]);
                }
                first = false;
                if (zoneOf && i < zoneOf->size()) ++zones[(*zoneOf)[i]];
                const auto k = key(c);
                const long long steps[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
                for (const auto& s : steps)
                {
                    const auto found = grid.find(pack(k.first + s[0], k.second + s[1]));
                    if (found == grid.end()) continue;
                    for (size_t j : found->second)
                        if (!seen[j] && std::abs(cells[j].at.z - c.at.z) <= rise) { seen[j] = 1; queue.push_back(j); }
                }
            }
            // A patch covers its square: the region's extent is the patches' edges.
            for (size_t k = 0; k < 2; ++k) { region.lo[k] -= size / 2; region.hi[k] += size / 2; }
            size_t most = 0;
            for (const auto& [zone, count] : zones) if (count > most) { most = count; region.zone = zone; }
            out.push_back(region);
        }
        std::stable_sort(out.begin(), out.end(), [](const Region& a, const Region& b)
        {
            if (a.patches != b.patches) return a.patches > b.patches;
            if (a.lo[0] != b.lo[0]) return a.lo[0] < b.lo[0];
            return a.lo[1] < b.lo[1];
        });
        return out;
    }

    struct Tally
    {
        std::array<size_t, 3> bands{};
        size_t Total() const { return bands[0] + bands[1] + bands[2]; }
        void Add(LS::Band band) { ++bands[static_cast<size_t>(band)]; }
    };
    // Square units and shares of the three bands.
    inline Json AreaJson(const Tally& t, double patchArea)
    {
        return {{"hidden", Whole(static_cast<double>(t.bands[0]) * patchArea)}, {"partial", Whole(static_cast<double>(t.bands[1]) * patchArea)},
                {"exposed", Whole(static_cast<double>(t.bands[2]) * patchArea)}, {"total", Whole(static_cast<double>(t.Total()) * patchArea)}};
    }
    inline Json PercentJson(const Tally& t)
    {
        return {{"hidden", Percent(t.bands[0], t.Total())}, {"partial", Percent(t.bands[1], t.Total())}, {"exposed", Percent(t.bands[2], t.Total())}};
    }
    inline std::string ZoneName(const std::map<int, std::string>& names, int zone)
    {
        const auto found = names.find(zone);
        return found != names.end() && !found->second.empty() ? found->second : zone < 0 ? std::string("unknown") : "Zone " + std::to_string(zone);
    }

    // The floor a point stands over: patches within radius across and from
    // kFloorBelow under it to kFloorAbove over it, and the nearest hidden
    // patch on that floor at any distance.
    inline Json NearJson(const std::vector<LS::Cell>& cells, const Probe& p, double patchArea)
    {
        Tally t;
        double nearest = -1;
        const LS::Cell* hidden = nullptr;
        for (const auto& c : cells)
        {
            if (c.at.z < p.at[2] - kFloorBelow || c.at.z > p.at[2] + kFloorAbove) continue;
            const double d = std::hypot(c.at.x - p.at[0], c.at.y - p.at[1]);
            if (d <= p.radius) t.Add(c.band);
            if (c.band == LS::Band::Hidden && (nearest < 0 || d < nearest)) { nearest = d; hidden = &c; }
        }
        Json out{{"id", p.id}, {"at", PointJson(p.at[0], p.at[1], p.at[2])}, {"radius", p.radius}, {"patches", t.Total()}, {"area", AreaJson(t, patchArea)}, {"percent", PercentJson(t)}};
        out["nearestHidden"] = hidden ? Json{{"distance", Whole(nearest)}, {"at", PointJson(hidden->at.x, hidden->at.y, hidden->at.z)}} : Json();
        return out;
    }
    // The floor along the straight line from one point to another: patches
    // within half the width across, from kFloorBelow under the line to
    // kFloorAbove over it.
    inline Json RouteJson(const std::vector<LS::Cell>& cells, const Route& r, double patchArea)
    {
        Tally t;
        const double dx = r.to[0] - r.from[0], dy = r.to[1] - r.from[1], length = std::hypot(dx, dy);
        for (const auto& c : cells)
        {
            const double s = length > 1e-6 ? std::clamp(((c.at.x - r.from[0]) * dx + (c.at.y - r.from[1]) * dy) / (length * length), 0.0, 1.0) : 0;
            const double x = r.from[0] + dx * s, y = r.from[1] + dy * s, z = r.from[2] + (r.to[2] - r.from[2]) * s;
            if (std::hypot(c.at.x - x, c.at.y - y) > r.width / 2) continue;
            if (c.at.z < z - kFloorBelow || c.at.z > z + kFloorAbove) continue;
            t.Add(c.band);
        }
        return {{"id", r.id}, {"from", PointJson(r.from[0], r.from[1], r.from[2])}, {"to", PointJson(r.to[0], r.to[1], r.to[2])}, {"length", Whole(length)},
                {"width", r.width}, {"patches", t.Total()}, {"area", AreaJson(t, patchArea)}, {"percent", PercentJson(t)}};
    }

    // The reply: cells are the banded patches, zoneOf each one's zone (-1
    // unknown), truncated whether sampling stopped at LightShadow::kMaxCells.
    inline Json ScanJson(const std::vector<LS::Cell>& cells, const std::vector<int>& zoneOf, const std::map<int, std::string>& names, const ScanRequest& r, bool truncated)
    {
        const double size = r.settings.cell, patchArea = size * size;
        auto zoneAt = [&](size_t i) { return i < zoneOf.size() ? zoneOf[i] : -1; };
        std::vector<size_t> kept;
        Tally all;
        std::map<int, Tally> zones;
        size_t unbaked = 0, onMeshes = 0;
        // Whether each zone is the one asked for, worked out once per zone.
        std::map<int, bool> wanted;
        auto inZone = [&](int zone)
        {
            auto found = wanted.find(zone);
            if (found == wanted.end()) found = wanted.emplace(zone, r.zone.Matches(zone, ZoneName(names, zone))).first;
            return found->second;
        };
        for (size_t i = 0; i < cells.size(); ++i)
        {
            const auto& c = cells[i];
            if (!r.box.Inside(c.at.x, c.at.y, c.at.z) || !inZone(zoneAt(i))) continue;
            kept.push_back(i);
            all.Add(c.band);
            zones[zoneAt(i)].Add(c.band);
            unbaked += c.baked < 0;
            onMeshes += c.mesh;
        }
        Json zoneRows = Json::array();
        for (const auto& [zone, t] : zones)
            zoneRows.push_back({{"zone", zone}, {"name", ZoneName(names, zone)}, {"patches", t.Total()}, {"area", AreaJson(t, patchArea)}, {"percent", PercentJson(t)}});
        auto regionRows = [&](LS::Band band)
        {
            Json rows = Json::array();
            const auto found = Regions(cells, kept, size, band, &zoneOf);
            for (size_t i = 0; i < found.size() && i < r.regions; ++i)
            {
                const auto& g = found[i];
                const double n = static_cast<double>(g.patches);
                rows.push_back({{"patches", g.patches}, {"area", Whole(n * patchArea)}, {"centroid", PointJson(g.sum[0] / n, g.sum[1] / n, g.sum[2] / n)},
                                {"min", PointJson(g.lo[0], g.lo[1], g.lo[2])}, {"max", PointJson(g.hi[0], g.hi[1], g.hi[2])}, {"zone", g.zone}, {"zoneName", ZoneName(names, g.zone)}});
            }
            return Json{{"count", found.size()}, {"largest", rows}};
        };
        const auto& s = r.settings;
        Json out{{"settings", {{"hiddenBelow", s.hiddenBelow}, {"exposedFrom", s.exposedFrom}, {"patchSize", s.cell}, {"chestHeight", s.chest}, {"source", SourceKey(s.source)},
                               {"meshShadows", s.meshShadows}, {"meshFloors", s.meshFloors}, {"spotCones", s.spotCones}}},
                 {"patches", kept.size()}, {"patchesSampled", cells.size()}, {"truncated", truncated}, {"area", AreaJson(all, patchArea)}, {"percent", PercentJson(all)},
                 {"unbaked", unbaked}, {"onMeshes", onMeshes}, {"zones", zoneRows},
                 {"regions", {{"exposed", regionRows(LS::Band::Exposed)}, {"hidden", regionRows(LS::Band::Hidden)}}}};
        if (!r.points.empty())
        {
            // Not "near": windows.h defines it away.
            Json around = Json::array();
            for (const auto& p : r.points) around.push_back(NearJson(cells, p, patchArea));
            out["near"] = around;
        }
        if (!r.routes.empty())
        {
            Json routes = Json::array();
            for (const auto& route : r.routes) routes.push_back(RouteJson(cells, route, patchArea));
            out["routes"] = routes;
        }
        if (r.maxPatches)
        {
            // An even spread over what was kept, not the first ones sampled.
            const size_t stride = (std::max)(size_t{1}, (kept.size() + r.maxPatches - 1) / r.maxPatches);
            Json samples = Json::array();
            for (size_t k = 0; k < kept.size() && samples.size() < r.maxPatches; k += stride)
            {
                const auto& c = cells[kept[k]];
                samples.push_back({{"at", PointJson(c.at.x, c.at.y, c.at.z)}, {"band", BandKey(c.band)}, {"brightness", Whole(c.value)},
                                   {"baked", c.baked < 0 ? Json() : Json(Whole(c.baked))}, {"lights", Whole(c.lights)}, {"zone", zoneAt(kept[k])}, {"mesh", c.mesh}});
            }
            out["samples"] = samples;
            out["samplesStride"] = stride;
            out["samplesTruncated"] = samples.size() < kept.size();
        }
        Json notes = Json::array();
        if (truncated)
            notes.push_back("Sampling stopped at " + std::to_string(LS::kMaxCells) + " patches, so some floor is left out: pass a larger patchSize or a box.");
        if (all.Total() && unbaked * 2 > all.Total() && s.source != LS::Source::Lights)
            notes.push_back("Most of this floor has no baked lighting yet: build the lighting (map_build what all) before judging cover.");
        if (!all.Total()) notes.push_back("No walkable floor was found here: build the geometry, or widen the box or zone.");
        notes.push_back(std::string("An estimate of brightness at chest height (RE+ Light and Shadow Map), not the game's own visibility formula: projectors, movers and flicker are not counted."));
        out["notes"] = notes;
        return out;
    }

    // ------------------------------------------------------ reach.status

    // Where a run stands, as Reachability.cpp keeps it.
    struct ReachReport
    {
        std::string status = "idle";  // idle, running, done, stopped
        unsigned run = 0;             // the run's number, counted from the editor's start
        unsigned teams = 0;           // the teams it works out: 1 spies, 2 mercs
        bool stale = false;           // done, but the map's content changed since
        std::string message;          // why it stopped or could not start
        double cell = 32, seconds = 0;
        std::array<size_t, 2> nodes{}; // places each team's fill reached (so far, while running)
        std::array<bool, 2> worked{}, truncated{};
        Reach::Summary summary;       // when done: cells by who reaches them
        std::vector<Reach::Finding> findings;
    };
    inline Json ReachStatusJson(const ReachReport& r)
    {
        const double area = r.cell * r.cell;
        const bool done = r.status == "done";
        Json teams = Json::object();
        for (int team : {Reach::kSpy, Reach::kMerc})
        {
            const auto t = static_cast<size_t>(team);
            if (!(r.teams & (1u << team))) continue;
            // Done: one cell per square and floor either team stands on, as reach.cells lists them.
            const size_t cells = done ? r.summary.both + (team == Reach::kSpy ? r.summary.spies : r.summary.mercs) : r.nodes[t];
            teams[team == Reach::kSpy ? "spy" : "merc"] = {{"worked", r.worked[t]}, {"cells", cells}, {"area", Whole(static_cast<double>(cells) * area)}, {"truncated", r.truncated[t]}};
        }
        Json out{{"run", r.run}, {"status", r.status}, {"done", done}, {"stale", r.stale}, {"team", TeamsName(r.teams)}, {"cell", r.cell}, {"seconds", Tenth(r.seconds)}, {"teams", teams}};
        if (!r.message.empty()) out["message"] = r.message;
        if (done)
        {
            out["cells"] = {{"both", r.summary.both}, {"spiesOnly", r.summary.spies}, {"mercsOnly", r.summary.mercs}};
            Json unreachable = Json::array(), pickups = Json::array(), starts = Json::array(), notes = Json::array();
            for (const auto& f : r.findings)
            {
                const auto actor = f.actors.empty() ? Json() : Json(f.actors.front());
                if (f.check == "Spies cannot reach" || f.check == "Mercs cannot reach")
                    unreachable.push_back({{"team", f.check[0] == 'S' ? "spy" : "merc"}, {"actor", actor}, {"message", f.message}});
                else if (f.check == "Pickup out of reach") pickups.push_back({{"actor", actor}, {"message", f.message}});
                else if (f.check == "Start reaches nothing") starts.push_back({{"actor", actor}, {"message", f.message}});
                else notes.push_back(f.message);
            }
            out["unreachable"] = unreachable;
            out["pickups"] = pickups;
            out["starts"] = starts;
            out["notes"] = notes;
        }
        out["notModelled"] = std::string(Reach::kNotModelled) + ".";
        return out;
    }

    // ------------------------------------------------------- reach.cells

    constexpr size_t kMaxCells = 20000;
    // {team?, box?, max?}: the cells either team (or the one asked for)
    // stands on, an even spread of at most max.
    inline Json ReachCellsJson(const std::vector<Reach::Patch>& patches, double cell, unsigned teams, const Box& box, size_t max)
    {
        std::vector<size_t> kept;
        for (size_t i = 0; i < patches.size(); ++i)
        {
            const auto& p = patches[i];
            if ((p.teams & teams) && box.Inside(p.at[0], p.at[1], p.at[2])) kept.push_back(i);
        }
        const size_t stride = max ? (std::max)(size_t{1}, (kept.size() + max - 1) / max) : 1;
        Json cells = Json::array();
        for (size_t k = 0; max && k < kept.size() && cells.size() < max; k += stride)
        {
            const auto& p = patches[kept[k]];
            cells.push_back({{"at", PointJson(p.at[0], p.at[1], p.at[2])}, {"teams", TeamsName(p.teams)}});
        }
        return {{"cell", cell}, {"team", TeamsName(teams)}, {"total", kept.size()}, {"area", Whole(static_cast<double>(kept.size()) * cell * cell)},
                {"shown", cells.size()}, {"stride", stride}, {"truncated", cells.size() < kept.size()}, {"cells", cells}};
    }

    // ------------------------------------------------- renderbudget.scan

    namespace RB = RenderBudget;
    inline const char* MetricKey(int metric)
    {
        static const char* keys[] = {"staticMeshes", "triangles", "actors", "bspNodes", "materials", "textures", "emitters"};
        return metric >= 0 && metric < RB::MetricCount ? keys[metric] : "";
    }
    struct BudgetRequest { ZoneFilter zone; size_t top = 10; };
    inline BudgetRequest ReadBudget(const Json& q)
    {
        if (!q.is_object()) Invalid("renderbudget.scan takes an object of arguments.");
        BudgetRequest r;
        r.zone = ReadZone(q);
        r.top = static_cast<size_t>(Integer(q, "top", 10, 1, 100));
        return r;
    }
    inline Json TotalsJson(const RB::Totals& t)
    {
        return {{"staticMeshes", t.staticMeshes}, {"triangles", t.Triangles()}, {"meshTriangles", t.meshTriangles}, {"bspTriangles", t.bspTriangles},
                {"actors", t.actors}, {"drawnActors", t.drawnActors}, {"bspNodes", t.bspNodes}, {"bspSurfaces", t.bspSurfaces},
                {"materials", t.materials}, {"textures", t.textures}, {"emitters", t.emitters}};
    }
    inline Json GuidelinesJson(const RB::Guidelines& g)
    {
        Json perZone = Json::object();
        for (int metric = 0; metric < RB::MetricCount; ++metric) perZone[MetricKey(metric)] = g.perZone[static_cast<size_t>(metric)];
        return {{"perZone", perZone}, {"meshTriangles", g.meshTriangles},
                {"basis", "RE+ guideline: the densest zone of any shipped Versus map, and its heaviest placed mesh ([RenderBudget] in Reloaded_Editor.ini changes them)"}};
    }
    // The actor paths of some items, the first most of them.
    inline Json PathsJson(const std::vector<int>& items, const std::vector<std::string>& paths, size_t most)
    {
        Json out = Json::array();
        for (int i : items)
        {
            if (out.size() >= most) break;
            if (i >= 0 && static_cast<size_t>(i) < paths.size()) out.push_back(paths[static_cast<size_t>(i)]);
        }
        return out;
    }
    inline Json MeshesJson(const RB::Scene& scene, const std::vector<int>* items, const std::vector<std::string>& paths, size_t top)
    {
        const auto costs = RB::MeshCosts(scene, items);
        Json rows = Json::array();
        for (size_t i = 0; i < costs.size() && i < top; ++i)
        {
            const auto& m = costs[i];
            rows.push_back({{"mesh", m.mesh}, {"copies", m.copies}, {"trianglesEach", m.trianglesEach}, {"triangles", m.triangles}, {"actors", PathsJson(m.items, paths, 5)}});
        }
        return {{"total", costs.size()}, {"rows", rows}};
    }
    inline Json ZoneJson(const RB::ZoneReport& zone, const RB::Guidelines& g)
    {
        Json over = Json::array();
        int worst = 0;
        double ratio = -1;
        for (int metric = 0; metric < RB::MetricCount; ++metric)
        {
            const auto m = static_cast<size_t>(metric);
            if (zone.over[m]) over.push_back(MetricKey(metric));
            const double share = g.perZone[m] > 0 ? static_cast<double>(zone.totals.Value(metric)) / g.perZone[m] : 0;
            if (share > ratio) { ratio = share; worst = metric; }
        }
        return {{"zone", zone.zone}, {"name", zone.name}, {"totals", TotalsJson(zone.totals)}, {"over", over}, {"status", zone.Over() ? "over" : "ok"},
                {"worst", {{"metric", MetricKey(worst)}, {"value", zone.totals.Value(worst)}, {"limit", g.perZone[static_cast<size_t>(worst)]}, {"ratio", std::round(ratio * 100) / 100}}}};
    }
    // The reply: scene, report and paths as RenderBudget.cpp measures them;
    // view and camera when the camera's view was measured too.
    inline Json BudgetJson(const RB::Scene& scene, const RB::Report& report, const std::vector<std::string>& paths, const BudgetRequest& r,
                           const RB::ViewReport* view = nullptr, const Json& camera = Json())
    {
        std::map<int, std::string> names;
        for (const auto& zone : report.zones) names[zone.zone] = zone.name;
        CheckZone(r.zone, names);
        Json zones = Json::array();
        size_t over = 0;
        const RB::ZoneReport* chosen = nullptr;
        for (const auto& zone : report.zones)
        {
            over += zone.Over();
            if (!r.zone.Matches(zone.zone, zone.name)) continue;
            if (r.zone.set && !chosen) chosen = &zone;
            zones.push_back(ZoneJson(zone, report.guidelines));
        }
        Json hotspots = Json::array();
        size_t shown = 0;
        for (const auto& h : report.hotspots)
        {
            if (r.zone.set && !(chosen && h.zone == chosen->zone)) continue;
            if (shown++ >= r.top) continue;
            hotspots.push_back({{"kind", h.kind == RB::Hotspot::Kind::Mesh ? "mesh" : "zone"}, {"zone", h.zone}, {"zoneName", ZoneName(names, h.zone)},
                                {"metric", MetricKey(h.metric)}, {"value", h.value}, {"limit", h.limit}, {"ratio", std::round(h.Ratio() * 100) / 100},
                                {"text", RB::HotspotLabel(h) + ": " + RB::HotspotText(h)}, {"actors", PathsJson(h.items, paths, 10)}, {"actorsTotal", h.items.size()}});
        }
        Json out{{"guidelines", GuidelinesJson(report.guidelines)}, {"map", TotalsJson(report.map.totals)}, {"zonesTotal", report.zones.size()}, {"zonesOver", over},
                 {"zones", zones}, {"hotspots", hotspots}, {"hotspotsTotal", shown},
                 {"meshes", MeshesJson(scene, chosen ? &chosen->items : nullptr, paths, r.top)}, {"meshesScope", chosen ? chosen->name : std::string("the whole map")}};
        if (view)
        {
            Json visible = Json::array();
            for (int zone : view->zones) visible.push_back(zone);
            out["view"] = {{"camera", camera}, {"cameraZone", view->visibility.cameraZone}, {"zones", visible}, {"allZones", view->visibility.allZones},
                           {"exact", view->visibility.exact}, {"totals", TotalsJson(view->totals)}, {"mapTriangles", view->mapTriangles},
                           {"percentOfMap", Percent(static_cast<size_t>((std::max)(0, view->totals.Triangles())), static_cast<size_t>((std::max)(0, view->mapTriangles)))},
                           {"drawnActors", view->drawnItems.size()}, {"meshes", MeshesJson(scene, &view->drawnItems, paths, r.top)}};
        }
        return out;
    }
}
