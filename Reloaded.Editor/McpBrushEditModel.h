#pragma once
// brush.polygons and brush.setvertices' pure part (McpNative.inl reads and
// writes the brush): a brush's polygons in its own space or the world's, the
// vertex edits an agent asks for resolved to the polygon vertices they move,
// and what the brush must still be before any of them is written. Every
// changed polygon stays whole through the editor's polygon cleanup, planar,
// convex and facing the way it did; a CSG brush that was closed stays closed,
// and one that was convex stays convex. Nothing here reads the editor, so the
// tests compile it alone (with RecoveredPolygonImport.cpp).
#include "McpBridgeModel.h"
#include "RecoveredPolygonImport.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace Mcp::BrushEdit
{
    using Json = Workflow::Json;
    using Vector = Workflow::Vector;
    using Polygon = std::vector<Vector>;

    // FPoly::Vertex in this editor; a polygon has 3 to 16.
    constexpr size_t kMaxVertices = 16;
    constexpr size_t kMaxEdits = 4096;
    constexpr size_t kDefaultShown = 256, kMaxShown = 4096;
    // THRESH_POINT_ON_PLANE: how far a vertex may sit off its polygon's
    // plane, outside the line of one of its polygon's edges, or in front of
    // the plane of a convex brush's face.
    constexpr double kOnPlane = 0.1;
    // How near a vertex must be to an edit's from to move with it.
    constexpr double kNear = 0.1;
    // Corners this close on every axis are one corner when edges are matched,
    // and how far a T-junction's corner may sit off the edge it splits.
    constexpr double kWeld = 0.01, kOnLine = 0.05;
    // Map JSON's polygon vertex range.
    constexpr double kRange = 1048576;
    // Corner and edge comparisons past this many give up (the answer is
    // "unknown"): a brush that large is never checked on the UI thread.
    constexpr size_t kMaxWork = 20000000;

    inline Vector Sub(const Vector& a, const Vector& b) { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }
    inline double Dot(const Vector& a, const Vector& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
    inline Vector Cross(const Vector& a, const Vector& b) { return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]}; }
    inline double Length(const Vector& a) { return std::sqrt(Dot(a, a)); }
    // The float the editor stores.
    inline double Stored(double value) { return static_cast<double>(static_cast<float>(value)); }
    inline Vector Stored(const Vector& v) { return {Stored(v[0]), Stored(v[1]), Stored(v[2])}; }
    // Shown to the agent to so many decimals (4: a ten-thousandth of a unit
    // is below a float's step at the sizes maps have, so 127.99999 reads 128).
    inline double Tidy(double value, int decimals = 4)
    {
        const double scale = decimals >= 6 ? 1e6 : decimals == 3 ? 1e3 : 1e4;
        const double rounded = std::round(value * scale) / scale;
        return rounded == 0 ? 0.0 : rounded;
    }
    inline Json TidyJson(const Vector& v, int decimals = 4) { return Json::array({Tidy(v[0], decimals), Tidy(v[1], decimals), Tidy(v[2], decimals)}); }
    // A number in a message: at most so many decimals, no trailing zeros.
    inline std::string Number(double value, int decimals = 4)
    {
        char text[48] = {};
        std::snprintf(text, sizeof(text), "%.*f", decimals, Tidy(value, decimals));
        std::string out = text;
        if (out.find('.') != std::string::npos)
        {
            while (out.back() == '0') out.pop_back();
            if (out.back() == '.') out.pop_back();
        }
        return out == "-0" ? "0" : out;
    }

    // FCoords as an actor's ToWorld and ToLocal (vtable 0xac and 0xa8) fill
    // them: the origin, then the X, Y and Z axes, twelve floats.
    struct Coords { Vector origin{}, x{1, 0, 0}, y{0, 1, 0}, z{0, 0, 1}; };
    inline Coords FromFloats(const std::array<float, 12>& c)
    {
        Coords out;
        for (int i = 0; i < 3; ++i)
        {
            out.origin[i] = c[i];
            out.x[i] = c[3 + i];
            out.y[i] = c[6 + i];
            out.z[i] = c[9 + i];
        }
        return out;
    }
    // FVector::TransformPointBy (0x10eb2ba0): the point less the origin,
    // along each axis, kept as the float the editor keeps.
    inline Vector Transform(const Vector& point, const Coords& c)
    {
        const auto d = Sub(point, c.origin);
        return {Stored(Dot(d, c.x)), Stored(Dot(d, c.y)), Stored(Dot(d, c.z))};
    }
    inline std::vector<Polygon> Transform(const std::vector<Polygon>& polygons, const Coords& c)
    {
        std::vector<Polygon> out;
        out.reserve(polygons.size());
        for (const auto& p : polygons)
        {
            Polygon moved;
            for (const auto& v : p) moved.push_back(Transform(v, c));
            out.push_back(std::move(moved));
        }
        return out;
    }

    // The polygon's unit normal by its winding (Newell), as FPoly::CalcNormal
    // makes it; zero when it has no area.
    inline Vector Normal(const Polygon& p)
    {
        Vector n{};
        for (size_t i = 0; i < p.size(); ++i)
        {
            const auto& a = p[i];
            const auto& b = p[(i + 1) % p.size()];
            n[0] += (a[1] - b[1]) * (a[2] + b[2]);
            n[1] += (a[2] - b[2]) * (a[0] + b[0]);
            n[2] += (a[0] - b[0]) * (a[1] + b[1]);
        }
        const double length = Length(n);
        if (!(length > 1e-9)) return {};
        return {n[0] / length, n[1] / length, n[2] / length};
    }
    inline Vector Centre(const Polygon& p)
    {
        Vector c{};
        for (const auto& v : p)
            for (int a = 0; a < 3; ++a) c[a] += v[a] / static_cast<double>(p.size());
        return c;
    }
    // The vertex furthest off the plane through the polygon's centre along
    // its normal, and how far; -1 for a polygon with no area.
    inline int OffPlane(const Polygon& p, double& distance)
    {
        distance = 0;
        const auto n = Normal(p);
        if (n == Vector{}) return -1;
        const auto c = Centre(p);
        int worst = 0;
        for (size_t i = 0; i < p.size(); ++i)
        {
            const double d = std::abs(Dot(Sub(p[i], c), n));
            if (d > distance) { distance = d; worst = static_cast<int>(i); }
        }
        return worst;
    }
    // A vertex outside the line of one of the polygon's edges (seen along
    // its normal) by more than kOnPlane, or -1 when the polygon is convex.
    // Points on an edge's line (a T-junction's) are allowed; a polygon that
    // crosses itself always has one outside.
    inline int Reflex(const Polygon& p, size_t* edge = nullptr)
    {
        const auto n = Normal(p);
        if (n == Vector{}) return -1;
        for (size_t i = 0; i < p.size(); ++i)
        {
            const auto& a = p[i];
            const auto along = Sub(p[(i + 1) % p.size()], a);
            const double length = Length(along);
            if (length < 1e-9) continue;
            for (size_t k = 0; k < p.size(); ++k)
                if (Dot(Cross(along, Sub(p[k], a)), n) / length < -kOnPlane)
                {
                    if (edge) *edge = i;
                    return static_cast<int>(k);
                }
        }
        return -1;
    }

    // A brush's corners as numbers: a corner within kWeld on every axis of
    // one seen before is that one (the lowest number, when several are).
    class Corners
    {
    public:
        size_t Of(const Vector& p)
        {
            const auto cell = Cell(p);
            size_t found = points.size();
            for (long long dx = -1; dx <= 1; ++dx)
                for (long long dy = -1; dy <= 1; ++dy)
                    for (long long dz = -1; dz <= 1; ++dz)
                    {
                        const auto at = cells.find({cell[0] + dx, cell[1] + dy, cell[2] + dz});
                        if (at == cells.end()) continue;
                        for (const auto index : at->second)
                            if (index < found && std::abs(points[index][0] - p[0]) <= kWeld && std::abs(points[index][1] - p[1]) <= kWeld &&
                                std::abs(points[index][2] - p[2]) <= kWeld)
                                found = index;
                    }
            if (found < points.size()) return found;
            points.push_back(p);
            cells[cell].push_back(points.size() - 1);
            return points.size() - 1;
        }
        const std::vector<Vector>& Points() const { return points; }

    private:
        static std::array<long long, 3> Cell(const Vector& p)
        {
            std::array<long long, 3> cell{};
            for (int a = 0; a < 3; ++a) cell[a] = static_cast<long long>(std::floor(p[a] / kWeld));
            return cell;
        }
        std::vector<Vector> points;
        std::map<std::array<long long, 3>, std::vector<size_t>> cells;
    };

    // An edge of a polygon: the polygon, the vertex it starts at, and its two
    // corners.
    struct Edge { size_t polygon = 0, vertex = 0, from = 0, to = 0; };
    // The edges no other polygon runs back along: none for a closed brush.
    // An edge may be run back along by several shorter ones, the pieces of a
    // T-junction. At most limit are listed; past kMaxWork every edge without
    // an exact partner is.
    inline std::vector<Edge> OpenEdges(const std::vector<Polygon>& polygons, size_t limit = 64)
    {
        Corners corners;
        std::vector<Edge> edges;
        for (size_t i = 0; i < polygons.size(); ++i)
        {
            const auto& p = polygons[i];
            std::vector<size_t> at;
            for (const auto& v : p) at.push_back(corners.Of(v));
            for (size_t k = 0; k < p.size(); ++k)
                if (at[k] != at[(k + 1) % p.size()]) edges.push_back({i, k, at[k], at[(k + 1) % p.size()]});
        }
        std::map<std::pair<size_t, size_t>, size_t> count;
        for (const auto& e : edges) ++count[{e.from, e.to}];
        std::vector<Edge> unmatched;
        for (const auto& e : edges)
        {
            const auto back = count.find({e.to, e.from});
            if (back == count.end() || back->second != count.at({e.from, e.to})) unmatched.push_back(e);
        }
        if (unmatched.empty()) return {};
        if (unmatched.size() * edges.size() > kMaxWork)
        {
            if (unmatched.size() > limit) unmatched.resize(limit);
            return unmatched;
        }
        const auto& points = corners.Points();
        std::vector<Edge> open;
        for (const auto& e : unmatched)
        {
            const auto& a = points[e.from];
            const auto along = Sub(points[e.to], a);
            const double length = Length(along);
            const Vector u{along[0] / length, along[1] / length, along[2] / length};
            // Where an edge running back along this one starts and ends on it.
            auto onLine = [&](const Vector& q, double& t)
            {
                const auto w = Sub(q, a);
                t = Dot(w, u);
                const Vector off{w[0] - t * u[0], w[1] - t * u[1], w[2] - t * u[2]};
                return Length(off) <= kOnLine;
            };
            std::vector<std::pair<double, double>> spans;
            for (const auto& f : edges)
            {
                if (Dot(Sub(points[f.to], points[f.from]), u) >= 0) continue;
                double start = 0, end = 0;
                if (!onLine(points[f.from], start) || !onLine(points[f.to], end)) continue;
                spans.push_back({(std::max)(0.0, end), (std::min)(length, start)});
            }
            std::sort(spans.begin(), spans.end());
            double reached = 0;
            for (const auto& span : spans)
            {
                if (span.first > reached + kWeld) break;
                reached = (std::max)(reached, span.second);
            }
            if (reached < length - kWeld) open.push_back(e);
            if (open.size() >= limit) break;
        }
        return open;
    }
    inline bool Closed(const std::vector<Polygon>& polygons) { return !polygons.empty() && OpenEdges(polygons, 1).empty(); }

    // Whether no corner of the brush lies in front of any polygon's plane by
    // more than kOnPlane, which a closed brush wound outward needs to be
    // convex. Unknown past kMaxWork comparisons.
    enum class Shape { Convex, Concave, Unknown };
    struct Bulge { size_t polygon = 0; Vector corner{}; double distance = 0; };
    inline Shape SolidShape(const std::vector<Polygon>& polygons, Bulge* bulge = nullptr)
    {
        Corners corners;
        for (const auto& p : polygons)
            for (const auto& v : p) corners.Of(v);
        const auto& points = corners.Points();
        if (polygons.size() * points.size() > kMaxWork) return Shape::Unknown;
        for (size_t i = 0; i < polygons.size(); ++i)
        {
            const auto n = Normal(polygons[i]);
            if (n == Vector{}) continue;
            const auto c = Centre(polygons[i]);
            for (const auto& q : points)
            {
                const double d = Dot(Sub(q, c), n);
                if (d <= kOnPlane) continue;
                if (bulge) *bulge = {i, q, d};
                return Shape::Concave;
            }
        }
        return Shape::Convex;
    }

    // What brush.polygons reports and brush.setvertices' before must match:
    // FNV-1a of the polygon and vertex counts and the stored floats' bits, as
    // 16 hex digits.
    inline std::string Fingerprint(const std::vector<Polygon>& local)
    {
        uint64_t hash = 1469598103934665603ull;
        auto mix = [&](uint32_t value)
        {
            for (int i = 0; i < 4; ++i)
            {
                hash ^= (value >> (8 * i)) & 0xffu;
                hash *= 1099511628211ull;
            }
        };
        mix(static_cast<uint32_t>(local.size()));
        for (const auto& p : local)
        {
            mix(static_cast<uint32_t>(p.size()));
            for (const auto& v : p)
                for (const double c : v)
                {
                    const float f = static_cast<float>(c);
                    uint32_t bits = 0;
                    std::memcpy(&bits, &f, sizeof(bits));
                    mix(bits);
                }
        }
        char text[17] = {};
        std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(hash));
        return text;
    }

    [[noreturn]] inline void Invalid(const std::string& message, const std::string& reason = {}, Json details = Json())
    {
        throw Bridge::Error(Bridge::Code::Invalid, message, reason, std::move(details));
    }
    [[noreturn]] inline void Refuse(const std::string& message, const std::string& reason, Json details = Json())
    {
        throw Bridge::Error(Bridge::Code::Refused, message, reason, std::move(details));
    }
    inline std::string Text(const Vector& v) { return "[" + Number(v[0]) + ", " + Number(v[1]) + ", " + Number(v[2]) + "]"; }
    inline std::string Units(double distance) { return Number(distance, 3); }
    // [x, y, z] numbers inside Map JSON's range.
    inline Vector Point(const Json& value, const std::string& what)
    {
        if (!value.is_array() || value.size() != 3) Invalid(what + " must be [x, y, z].");
        Vector out{};
        for (size_t i = 0; i < 3; ++i)
        {
            if (!value[i].is_number() || !std::isfinite(value[i].get<double>()) || std::abs(value[i].get<double>()) > kRange)
                Invalid(what + " must be [x, y, z] numbers within " + std::to_string(static_cast<long long>(kRange)) + ".");
            out[i] = value[i].get<double>();
        }
        return out;
    }
    // "local" or "world" (the default).
    inline bool World(const Json& space)
    {
        if (space.is_null()) return true;
        if (space.is_string() && (space == "world" || space == "local")) return space == "world";
        Invalid("space is \"world\" (the default: as the viewports show the brush) or \"local\" (as the brush stores its polygons, relative to its Location).");
    }

    // One edit: {polygon, vertex, to} moves that vertex alone; {from, to}
    // moves every vertex at from (within kNear), in every polygon, so the
    // edges they share stay closed.
    struct Edit { bool at = false; size_t polygon = 0, vertex = 0; Vector from{}, to{}; };
    // name: the list as the caller calls it (edits, or actors_edit's vertices).
    inline std::vector<Edit> ParseEdits(const Json& edits, const std::string& name = "edits")
    {
        if (!edits.is_array() || edits.empty() || edits.size() > kMaxEdits)
            Invalid(name + " is a list of 1 to " + std::to_string(kMaxEdits) + " moves: {from: [x, y, z], to: [x, y, z]} or {polygon, vertex, to}.");
        std::vector<Edit> out;
        for (size_t i = 0; i < edits.size(); ++i)
        {
            const auto& e = edits[i];
            const auto where = name + "[" + std::to_string(i) + "]";
            if (!e.is_object()) Invalid(where + " must be {from, to} or {polygon, vertex, to}.");
            for (auto it = e.begin(); it != e.end(); ++it)
                if (it.key() != "from" && it.key() != "to" && it.key() != "polygon" && it.key() != "vertex")
                    Invalid(where + " has " + it.key() + "; an edit is {from, to} or {polygon, vertex, to}.");
            if (!e.contains("to")) Invalid(where + " needs to: where the vertex goes, [x, y, z].");
            Edit edit;
            edit.to = Point(e.at("to"), where + ".to");
            const bool indexed = e.contains("polygon") || e.contains("vertex");
            if (indexed == e.contains("from")) Invalid(where + " names its vertex one way: by from ([x, y, z]) or by polygon and vertex.");
            if (indexed)
            {
                auto index = [&](const char* key)
                {
                    if (!e.contains(key) || !e.at(key).is_number_integer() || e.at(key).get<long long>() < 0 || e.at(key).get<long long>() > 1000000)
                        Invalid(where + " needs polygon and vertex: indices from 0, as brush.polygons lists them.");
                    return static_cast<size_t>(e.at(key).get<long long>());
                };
                edit.at = true;
                edit.polygon = index("polygon");
                edit.vertex = index("vertex");
            }
            else edit.from = Point(e.at("from"), where + ".from");
            out.push_back(edit);
        }
        return out;
    }

    // The polygon vertices the edits move and where to, in the space the
    // polygons are given in (shown: as brush.polygons listed them).
    using Targets = std::map<std::pair<size_t, size_t>, Vector>;
    inline Targets Resolve(const std::vector<Polygon>& shown, const std::vector<Edit>& edits)
    {
        Targets targets;
        auto set = [&](size_t i, size_t polygon, size_t vertex, const Vector& to)
        {
            const auto [at, added] = targets.emplace(std::make_pair(polygon, vertex), to);
            if (!added && Length(Sub(at->second, to)) > 1e-6)
                Invalid("edits[" + std::to_string(i) + "] moves polygon " + std::to_string(polygon) + " vertex " + std::to_string(vertex) + " to " + Text(to) +
                            ", but an earlier edit moves it to " + Text(at->second) + ".",
                        "conflicting_edits", Json{{"edit", i}, {"polygon", polygon}, {"vertex", vertex}});
        };
        for (size_t i = 0; i < edits.size(); ++i)
        {
            const auto& e = edits[i];
            const auto where = "edits[" + std::to_string(i) + "]";
            if (e.at)
            {
                if (e.polygon >= shown.size())
                    Invalid(where + ": the brush has " + std::to_string(shown.size()) + " polygons, 0 to " + std::to_string(shown.size() - 1) + ".", "no_vertex");
                if (e.vertex >= shown[e.polygon].size())
                    Invalid(where + ": polygon " + std::to_string(e.polygon) + " has " + std::to_string(shown[e.polygon].size()) + " vertices, 0 to " +
                                std::to_string(shown[e.polygon].size() - 1) + ".",
                            "no_vertex");
                set(i, e.polygon, e.vertex, e.to);
                continue;
            }
            bool any = false;
            double nearest = -1;
            size_t nearPolygon = 0, nearVertex = 0;
            for (size_t p = 0; p < shown.size(); ++p)
                for (size_t v = 0; v < shown[p].size(); ++v)
                {
                    const double d = Length(Sub(shown[p][v], e.from));
                    if (d <= kNear) { any = true; set(i, p, v, e.to); }
                    else if (nearest < 0 || d < nearest) { nearest = d; nearPolygon = p; nearVertex = v; }
                }
            if (!any)
                Invalid(where + ": no vertex of the brush is within " + Units(kNear) + " of " + Text(e.from) +
                            (nearest < 0 ? std::string(".")
                                         : "; the nearest is " + Text(shown[nearPolygon][nearVertex]) + " (polygon " + std::to_string(nearPolygon) + ", vertex " +
                                               std::to_string(nearVertex) + "), " + Units(nearest) + " away. Read the brush again (map_query what:\"brush\")."),
                        "no_vertex", Json{{"edit", i}});
        }
        return targets;
    }

    // Why the editor's polygon cleanup (FPoly::Fix and CalcNormal, modelled
    // by RecoveredPolygonImport::Prepare) would drop or reshape a polygon:
    // "" when it keeps it whole.
    inline std::string Cleanup(const Polygon& p)
    {
        std::vector<RecoveredPolygonImport::Vec3> points;
        for (const auto& v : p) points.push_back({v[0], v[1], v[2]});
        const auto prepared = RecoveredPolygonImport::Prepare(points);
        if (prepared.accepted() && prepared.collapsedVertexCount == 0) return {};
        if (prepared.reason == RecoveredPolygonImport::Reason::TooManyVertices) return "has more than 16 vertices";
        if (prepared.collapsedVertexCount) return "would have two neighbouring vertices within 0.002 of each other, which the editor merges";
        return "would have no area";
    }

    struct Brush
    {
        std::vector<Polygon> polygons; // local, as the editor stores them
        Coords toWorld, toLocal;
        bool csg = false;              // CSG_Add or CSG_Subtract, not a volume or mover
    };
    struct Moved { size_t polygon = 0, vertex = 0; Vector from{}, to{}; }; // local
    struct Planned
    {
        std::vector<Polygon> after;   // local
        std::vector<Moved> moved;
        std::vector<size_t> polygons; // the changed ones
        bool closed = false, convex = false; // what the CSG brush was, and is still
    };

    // Each changed polygon whole, planar, convex and facing as before.
    inline void CheckPolygon(const Polygon& before, const Polygon& after, size_t index)
    {
        const auto name = "Polygon " + std::to_string(index);
        const Json at{{"polygon", index}};
        if (const auto why = Cleanup(after); !why.empty())
            Refuse(name + " " + why + ". Move fewer of its vertices onto each other; a change of shape needs a new polygons brush (map_changes_apply).", "degenerate", at);
        const auto was = Normal(before), now = Normal(after);
        if (was != Vector{} && Dot(was, now) <= 0)
            Refuse(name + " would turn inside out (its vertices would wind the other way).", "flipped", at);
        double distance = 0;
        const int off = OffPlane(after, distance);
        if (off >= 0 && distance > kOnPlane)
            Refuse(name + " would not be planar: vertex " + std::to_string(off) + " would sit " + Units(distance) + " units off the polygon's plane (at most " +
                       Units(kOnPlane) + "). Move the polygon's other vertices with it.",
                   "non_planar", {{"polygon", index}, {"vertex", off}, {"distance", Tidy(distance, 3)}});
        size_t edge = 0;
        if (const int reflex = Reflex(after, &edge); reflex >= 0)
            Refuse(name + " would not be convex: vertex " + std::to_string(reflex) + " would lie outside its edge from vertex " + std::to_string(edge) + ".", "non_convex",
                   {{"polygon", index}, {"vertex", reflex}});
    }

    // The edits resolved and checked against the brush, written nowhere.
    // world: the edits are in world space (as the viewports show the brush),
    // else in the brush's own. Refused (code refused) with the reason and
    // the polygon at fault in details: degenerate, flipped, non_planar,
    // non_convex (a polygon, or a CSG brush that was convex), not_closed (a
    // CSG brush that was closed).
    inline Planned Plan(const Brush& brush, const Json& edits, bool world)
    {
        const auto parsed = ParseEdits(edits);
        const auto shown = world ? Transform(brush.polygons, brush.toWorld) : brush.polygons;
        const auto targets = Resolve(shown, parsed);
        Planned out;
        out.after = brush.polygons;
        std::set<size_t> changed;
        for (const auto& [at, to] : targets)
        {
            const auto local = world ? Transform(to, brush.toLocal) : Stored(to);
            for (const double c : local)
                if (!std::isfinite(c) || std::abs(c) > kRange) Invalid("A vertex would move out of range: " + Text(to) + ".", "out_of_range");
            auto& vertex = out.after[at.first][at.second];
            if (vertex == local) continue;
            out.moved.push_back({at.first, at.second, vertex, local});
            vertex = local;
            changed.insert(at.first);
        }
        out.polygons.assign(changed.begin(), changed.end());
        if (out.moved.empty()) return out;
        for (const auto index : out.polygons) CheckPolygon(brush.polygons[index], out.after[index], index);
        if (!brush.csg) return out;
        out.closed = Closed(brush.polygons);
        if (out.closed)
        {
            const auto open = OpenEdges(out.after, 64);
            if (!open.empty())
            {
                // The edge at fault in a polygon the edits changed, if there is one.
                auto fault = open.front();
                for (const auto& e : open)
                    if (changed.count(e.polygon)) { fault = e; break; }
                Refuse("The brush would no longer be closed: polygon " + std::to_string(fault.polygon) + "'s edge from vertex " + std::to_string(fault.vertex) +
                           " would have no polygon along it. Move a shared corner with {from, to}, which moves it in every polygon.",
                       "not_closed", {{"polygon", fault.polygon}, {"vertex", fault.vertex}});
            }
            out.convex = SolidShape(brush.polygons) == Shape::Convex;
            Bulge bulge;
            if (out.convex && SolidShape(out.after, &bulge) == Shape::Concave)
                Refuse("The brush would no longer be convex: its corner at " + Text(world ? Transform(bulge.corner, brush.toWorld) : bulge.corner) +
                           " would lie " + Units(bulge.distance) + " units in front of polygon " + std::to_string(bulge.polygon) +
                           "'s plane. CSG needs convex brushes: split the shape into convex brushes (map_changes_apply polygons).",
                       "non_convex", {{"polygon", bulge.polygon}, {"distance", Tidy(bulge.distance, 3)}});
        }
        return out;
    }

    // One polygon of the editor's T3D export of a UPolys (UExporter at
    // 0x10ff6a40, type "t3d"): what it says besides the vertices, which are
    // read from memory unrounded.
    struct Exported
    {
        std::string texture;
        bool origin = false, axes = false, pan = false;
        Vector base{}, textureU{}, textureV{};
        long long panU = 0, panV = 0;
        size_t vertices = 0;
    };
    inline std::vector<Exported> ParsePolyList(const std::string& text)
    {
        std::vector<Exported> out;
        Exported current;
        bool inside = false;
        auto trim = [](const std::string& s)
        {
            const auto first = s.find_first_not_of(" \t\r");
            if (first == std::string::npos) return std::string();
            return s.substr(first, s.find_last_not_of(" \t\r") - first + 1);
        };
        auto starts = [](const std::string& s, const char* word)
        {
            const size_t n = std::strlen(word);
            if (s.size() < n) return false;
            for (size_t i = 0; i < n; ++i)
                if (std::tolower(static_cast<unsigned char>(s[i])) != std::tolower(static_cast<unsigned char>(word[i]))) return false;
            return s.size() == n || s[n] == ' ' || s[n] == '\t';
        };
        auto vector = [](const std::string& s, Vector& v)
        {
            const char* at = s.c_str();
            for (int a = 0; a < 3; ++a)
            {
                char* end = nullptr;
                v[a] = std::strtod(at, &end);
                if (end == at || !std::isfinite(v[a])) return false;
                at = end;
                while (*at == ' ' || *at == '\t') ++at;
                if (a < 2) { if (*at != ',') return false; ++at; }
            }
            return true;
        };
        auto value = [](const std::string& line, const std::string& key) -> std::pair<bool, std::string>
        {
            // KEY=value or KEY="value", as a whole word, any case.
            for (size_t at = 0; (at = line.find('=', at)) != std::string::npos; ++at)
            {
                size_t start = at;
                while (start > 0 && line[start - 1] != ' ' && line[start - 1] != '\t') --start;
                std::string name = line.substr(start, at - start);
                bool same = name.size() == key.size();
                for (size_t i = 0; same && i < name.size(); ++i)
                    same = std::tolower(static_cast<unsigned char>(name[i])) == std::tolower(static_cast<unsigned char>(key[i]));
                if (!same) continue;
                if (at + 1 < line.size() && line[at + 1] == '"')
                {
                    const auto close = line.find('"', at + 2);
                    return {true, line.substr(at + 2, close == std::string::npos ? std::string::npos : close - at - 2)};
                }
                const auto end = line.find_first_of(" \t", at + 1);
                return {true, line.substr(at + 1, end == std::string::npos ? std::string::npos : end - at - 1)};
            }
            return {false, {}};
        };
        size_t from = 0;
        while (from <= text.size())
        {
            auto to = text.find('\n', from);
            if (to == std::string::npos) to = text.size();
            const auto line = trim(text.substr(from, to - from));
            from = to + 1;
            if (starts(line, "Begin Polygon"))
            {
                current = Exported();
                inside = true;
                const auto texture = value(line, "Texture");
                if (texture.first && texture.second != "None" && texture.second != "none") current.texture = texture.second;
                continue;
            }
            if (!inside) continue;
            if (starts(line, "End Polygon")) { out.push_back(current); inside = false; continue; }
            if (starts(line, "Vertex")) ++current.vertices;
            else if (starts(line, "Origin")) current.origin = vector(line.substr(6), current.base);
            else if (starts(line, "TextureU")) current.axes = vector(line.substr(8), current.textureU);
            else if (starts(line, "TextureV")) current.axes = current.axes && vector(line.substr(8), current.textureV);
            else if (starts(line, "Pan"))
            {
                const auto u = value(line, "U"), v = value(line, "V");
                current.pan = u.first && v.first;
                current.panU = std::strtoll(u.second.c_str(), nullptr, 10);
                current.panV = std::strtoll(v.second.c_str(), nullptr, 10);
            }
        }
        return out;
    }

    // What brush.polygons reads of a brush.
    struct Face
    {
        Polygon vertices;     // local, as stored
        unsigned flags = 0;   // the polygon's PolyFlags (+0x140)
        bool exported = false;
        Exported surface;     // from the T3D export, when it matched
    };
    struct Snapshot
    {
        Json brush;           // {path, class}
        int csgOper = 0;      // ECsgOper: 0 active, 1 add, 2 subtract, 3 intersect, 4 deintersect
        bool csg = false, locked = false, builder = false;
        Vector location{}, prePivot{};
        Workflow::Rotation rotation{};
        Json polyFlags;       // the actor's PolyFlags, when it has them
        Coords toWorld, toLocal;
        std::vector<Face> faces;
    };
    inline const char* CsgName(int csgOper)
    {
        static const char* names[] = {"active", "add", "subtract", "intersect", "deintersect"};
        return csgOper >= 0 && csgOper < 5 ? names[csgOper] : "unknown";
    }
    inline std::vector<Polygon> LocalPolygons(const Snapshot& s)
    {
        std::vector<Polygon> out;
        for (const auto& f : s.faces) out.push_back(f.vertices);
        return out;
    }
    // brush.polygons' result: the first max polygons in world or local space.
    // The texture alignment (origin, textureU, textureV, pan) is the brush's
    // own, so only a local read lists it, ready for a polygons brush in Map
    // JSON (map_changes_apply).
    inline Json Describe(const Snapshot& s, bool world, size_t max)
    {
        const auto local = LocalPolygons(s);
        const auto shown = world ? Transform(local, s.toWorld) : local;
        Json polygons = Json::array();
        size_t vertices = 0;
        bool textures = !s.faces.empty();
        for (size_t i = 0; i < s.faces.size(); ++i)
        {
            vertices += shown[i].size();
            textures = textures && s.faces[i].exported;
            if (i >= max) continue;
            Json vertexList = Json::array();
            for (const auto& v : shown[i]) vertexList.push_back(TidyJson(v));
            Json item{{"index", i}, {"vertices", vertexList}, {"normal", TidyJson(Normal(shown[i]), 6)}, {"flags", s.faces[i].flags}};
            const auto& surface = s.faces[i].surface;
            if (s.faces[i].exported)
            {
                item["texture"] = surface.texture.empty() ? Json() : Json(surface.texture);
                if (!world)
                {
                    if (surface.origin) item["origin"] = TidyJson(surface.base);
                    if (surface.axes) { item["textureU"] = TidyJson(surface.textureU, 6); item["textureV"] = TidyJson(surface.textureV, 6); }
                    if (surface.pan && (surface.panU || surface.panV)) item["pan"] = Json::array({surface.panU, surface.panV});
                }
            }
            polygons.push_back(std::move(item));
        }
        const bool closed = Closed(local);
        const auto shape = closed ? SolidShape(local) : Shape::Concave;
        Json out{{"brush", s.brush},
                 {"csg", CsgName(s.csgOper)},
                 {"csgOper", s.csgOper},
                 {"location", TidyJson(s.location)},
                 {"rotation", s.rotation},
                 {"space", world ? "world" : "local"},
                 {"locked", s.locked},
                 {"closed", closed},
                 {"convex", shape == Shape::Convex},
                 {"polygonCount", s.faces.size()},
                 {"vertexCount", vertices},
                 {"fingerprint", Fingerprint(local)},
                 {"polygons", polygons}};
        if (s.prePivot != Vector{}) out["prePivot"] = TidyJson(s.prePivot);
        if (!s.polyFlags.is_null()) out["polyFlags"] = s.polyFlags;
        if (s.builder) out["builder"] = true;
        if (shape == Shape::Unknown) out["convex"] = nullptr;
        if (s.faces.size() > max) { out["truncated"] = true; out["shown"] = max; }
        Json notes = Json::array();
        if (!textures) notes.push_back("The editor's export of this brush did not match its polygons, so textures are left out.");
        if (world && s.rotation != Workflow::Rotation{})
            notes.push_back("The brush is rotated: world positions follow the viewports and the vertex tool, but this editor's geometry build ignores a brush's Rotation.");
        if (s.csg && !closed) notes.push_back("The brush is not closed, so CSG may leave holes; brush.setvertices does not require it to close.");
        if (!notes.empty()) out["notes"] = notes;
        return out;
    }
}
