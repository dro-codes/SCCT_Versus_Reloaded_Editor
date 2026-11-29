#pragma once
// ge.scan's pure part (McpLifecycle.cpp runs it): every geometric event of
// the open map, stock or placed by hand, as MAP EXPORT writes them: top-level
// "Begin GE ... End GE" blocks of the editor's own "GE ADD <KIND> X1=.. Y1=..
// Z1=.. X2=.." lines (RecoveredActorImport.cpp reads the same blocks back).
// The export is fed one line at a time, so the 32-bit editor never holds a
// large map's export in one string. Engine-free; the exe's tests run it over
// fixture exports too. Tests: tests/McpGeScanModelTests.cpp.
#include "McpBridgeModel.h"
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace Mcp::GeScan
{
    using Json = Workflow::Json;
    using Vector = Workflow::Vector;

    // One GE ADD line: its kind (the command's word in capitals: LG, HOH,
    // PIPE, LADDER, ZL, FENCE, POLE, or any other the export holds), its
    // points (X1 Y1 Z1 first), any other KEY=value it carries, and the line.
    struct Ge
    {
        std::string kind;
        std::vector<Vector> points;
        std::map<std::string, std::string> params;
        std::string raw;
    };

    inline std::string Upper(std::string_view text)
    {
        std::string out(text);
        for (auto& c : out) if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
        return out;
    }
    inline std::string_view Trim(std::string_view text)
    {
        const auto first = text.find_first_not_of(" \t\r");
        if (first == std::string_view::npos) return {};
        return text.substr(first, text.find_last_not_of(" \t\r") - first + 1);
    }
    // The next word of text, which then starts after it.
    inline std::string_view Word(std::string_view& text)
    {
        text = Trim(text);
        const auto end = text.find_first_of(" \t");
        const auto word = text.substr(0, end);
        text = end == std::string_view::npos ? std::string_view{} : text.substr(end);
        return word;
    }
    // A coordinate as the export writes it ("-2048.000000"), inside the world.
    inline std::optional<double> Number(std::string_view text)
    {
        if (text.empty() || text.size() > 40) return std::nullopt;
        const std::string copy(text);
        char* end = nullptr;
        const double value = std::strtod(copy.c_str(), &end);
        if (end != copy.c_str() + copy.size() || !std::isfinite(value) || std::abs(value) > 1000000) return std::nullopt;
        return value;
    }

    // "GE ADD LG X1=1 Y1=2 Z1=3 X2=4 Y2=5 Z2=6": the GE, or nothing when the
    // line is not a GE ADD or its points are not X1..Zn, each axis once.
    inline std::optional<Ge> ParseAdd(std::string_view line)
    {
        auto text = Trim(line);
        Ge ge;
        ge.raw = std::string(text);
        if (Upper(Word(text)) != "GE" || Upper(Word(text)) != "ADD") return std::nullopt;
        ge.kind = Upper(Word(text));
        if (ge.kind.empty() || ge.kind.find('=') != std::string::npos) return std::nullopt;
        std::map<int, Vector> points;
        std::map<int, int> axes;
        for (auto word = Word(text); !word.empty(); word = Word(text))
        {
            const auto equals = word.find('=');
            if (equals == std::string_view::npos || equals == 0) return std::nullopt;
            const auto key = Upper(word.substr(0, equals));
            const auto value = word.substr(equals + 1);
            const char axis = key[0];
            const auto digits = std::string_view(key).substr(1);
            if ((axis == 'X' || axis == 'Y' || axis == 'Z') && !digits.empty() && digits.size() <= 2 && digits.find_first_not_of("0123456789") == std::string_view::npos)
            {
                const int n = std::atoi(std::string(digits).c_str());
                const auto number = Number(value);
                const int bit = 1 << (axis - 'X');
                if (n < 1 || n > 16 || !number || (axes[n] & bit)) return std::nullopt;
                points[n][static_cast<size_t>(axis - 'X')] = *number;
                axes[n] |= bit;
                continue;
            }
            ge.params[key] = std::string(value);
        }
        int expected = 1;
        for (const auto& [n, point] : points)
        {
            if (n != expected++ || axes[n] != 7) return std::nullopt;
            ge.points.push_back(point);
        }
        if (ge.points.empty()) return std::nullopt;
        return ge;
    }

    // A coordinate to a thousandth of a unit, without a locale or "-0.000".
    inline std::string Fixed(double value)
    {
        const long long thousandths = std::llround(value * 1000);
        const unsigned long long whole = static_cast<unsigned long long>(thousandths < 0 ? -thousandths : thousandths);
        std::string fraction = std::to_string(whole % 1000);
        while (fraction.size() < 3) fraction.insert(fraction.begin(), '0');
        return (thousandths < 0 ? "-" : "") + std::to_string(whole / 1000) + "." + fraction;
    }
    // "LG 1.000 2.000 3.000 4.000 5.000 6.000": a GE's kind and points.
    inline std::string Canonical(const std::string& kind, const std::vector<Vector>& points)
    {
        std::string text = Upper(kind);
        for (const auto& point : points)
            for (double value : point) text += " " + Fixed(value);
        return text;
    }
    // The same GE has the same hash in every scan, wherever it is in the
    // export: FNV-1a over Canonical, as 16 hex digits.
    inline std::string Hash(const std::string& kind, const std::vector<Vector>& points)
    {
        uint64_t h = 1469598103934665603ull;
        for (unsigned char c : Canonical(kind, points)) { h ^= c; h *= 1099511628211ull; }
        static const char* digits = "0123456789abcdef";
        std::string out(16, '0');
        for (int i = 15; i >= 0; --i) { out[static_cast<size_t>(i)] = digits[h & 15]; h >>= 4; }
        return out;
    }

    // A kind as a filter names it: the GE ADD word, or the level spec's name
    // ("ledge", "zipline", ...), in any case.
    inline std::string KindWord(const std::string& name)
    {
        std::string key;
        for (char c : Upper(name)) if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) key += c;
        static const std::map<std::string, std::string> aliases = {
            {"LEDGE", "LG"}, {"LEDGEGRAB", "LG"}, {"HANDOVERHAND", "HOH"}, {"ZIPLINE", "ZL"}, {"CLIMBABLEFENCE", "FENCE"}};
        const auto found = aliases.find(key);
        return found == aliases.end() ? key : found->second;
    }

    // What a scan keeps: GEs crossing the box, of the kinds named, at most max.
    struct Filter
    {
        bool box = false;
        Vector low{}, high{};
        std::set<std::string> kinds;
        size_t max = 500;
    };
    constexpr size_t kMaxGes = 5000;
    // ge.scan's arguments {box: {min, max}, kinds: [...], max (1-5000, default 500)}.
    inline Filter ReadFilter(const Json& args)
    {
        auto invalid = [](const std::string& message) { return Bridge::Error(Bridge::Code::Invalid, message); };
        Filter filter;
        if (!args.is_object()) return filter;
        if (args.contains("box") && !args.at("box").is_null())
        {
            const auto& box = args.at("box");
            auto corner = [&](const char* key)
            {
                Vector v{};
                if (!box.is_object() || !box.contains(key) || !box.at(key).is_array() || box.at(key).size() != 3) throw invalid("box is {min: [x, y, z], max: [x, y, z]}.");
                for (size_t i = 0; i < 3; ++i)
                {
                    if (!box.at(key)[i].is_number() || !std::isfinite(box.at(key)[i].get<double>())) throw invalid("box is {min: [x, y, z], max: [x, y, z]}.");
                    v[i] = box.at(key)[i].get<double>();
                }
                return v;
            };
            filter.low = corner("min");
            filter.high = corner("max");
            for (size_t i = 0; i < 3; ++i)
                if (filter.low[i] > filter.high[i]) { const double t = filter.low[i]; filter.low[i] = filter.high[i]; filter.high[i] = t; }
            filter.box = true;
        }
        if (args.contains("kinds") && !args.at("kinds").is_null())
        {
            const auto& kinds = args.at("kinds");
            const Json list = kinds.is_array() ? kinds : Json::array({kinds});
            for (const auto& kind : list)
            {
                if (!kind.is_string() || KindWord(kind.get<std::string>()).empty()) throw invalid("kinds lists GE kinds: LG, HOH, PIPE, LADDER, ZL, FENCE, POLE (or ledge, hoh, pipe, ladder, zipline, fence, pole).");
                filter.kinds.insert(KindWord(kind.get<std::string>()));
            }
        }
        if (args.contains("max") && !args.at("max").is_null())
        {
            const auto& max = args.at("max");
            if (!max.is_number_integer() || max.get<long long>() < 1 || max.get<long long>() > static_cast<long long>(kMaxGes)) throw invalid("max is 1 to 5000 GEs.");
            filter.max = static_cast<size_t>(max.get<long long>());
        }
        return filter;
    }
    inline bool Inside(const Filter& filter, const Vector& p)
    {
        for (size_t i = 0; i < 3; ++i) if (p[i] < filter.low[i] || p[i] > filter.high[i]) return false;
        return true;
    }
    // A GE crosses the box when a point is inside it or its line (the first
    // two points: a zip line's ends, a ladder's foot and top) passes through it.
    inline bool InBox(const Filter& filter, const Ge& ge)
    {
        if (!filter.box) return true;
        for (const auto& p : ge.points) if (Inside(filter, p)) return true;
        if (ge.points.size() < 2) return false;
        const auto& a = ge.points[0];
        const auto& b = ge.points[1];
        double from = 0, to = 1;
        for (size_t i = 0; i < 3; ++i)
        {
            const double d = b[i] - a[i];
            if (std::abs(d) < 1e-12)
            {
                if (a[i] < filter.low[i] || a[i] > filter.high[i]) return false;
                continue;
            }
            double t0 = (filter.low[i] - a[i]) / d, t1 = (filter.high[i] - a[i]) / d;
            if (t0 > t1) { const double t = t0; t0 = t1; t1 = t; }
            if (t0 > from) from = t0;
            if (t1 < to) to = t1;
            if (from > to) return false;
        }
        return true;
    }

    inline Json ToJson(const Ge& ge, size_t index)
    {
        Json points = Json::array();
        for (const auto& p : ge.points) points.push_back(p);
        Json out{{"index", index}, {"kind", ge.kind}, {"points", points}, {"hash", Hash(ge.kind, ge.points)}, {"raw", ge.raw}};
        if (!ge.params.empty()) out["params"] = ge.params;
        return out;
    }

    constexpr const char* kIndexNote =
        "index is a GE's position in the map export (every GE, before box and kinds are applied), not a stable ID: adding or deleting a GE moves the ones "
        "after it. hash (the kind and the points) names the same GE in every scan.";

    // The export, a line at a time.
    class Scanner
    {
    public:
        explicit Scanner(Filter given = {}) : filter(std::move(given)) {}
        // One line, with or without its line break.
        void Line(std::string_view line)
        {
            if (first)
            {
                first = false;
                if (line.size() >= 3 && line.compare(0, 3, "\xEF\xBB\xBF") == 0) line.remove_prefix(3);
            }
            auto text = Trim(line);
            if (text.empty()) return;
            auto rest = text;
            const auto verb = Upper(Word(rest));
            if (verb == "BEGIN" || verb == "END")
            {
                const auto kind = Upper(Word(rest));
                if (verb == "BEGIN") blocks.push_back(kind);
                else if (!blocks.empty() && blocks.back() == kind) blocks.pop_back();
                return;
            }
            // Only a top-level GE block, directly inside Begin Map.
            if (blocks.empty() || blocks.back() != "GE" || blocks.size() > 2 || (blocks.size() == 2 && blocks[0] != "MAP")) return;
            const bool add = verb == "GE" && Upper(Word(rest)) == "ADD";
            const auto ge = add ? ParseAdd(text) : std::nullopt;
            if (!ge)
            {
                ++unparsed;
                if (examples.size() < 3) examples.push_back(std::string(text.substr(0, 200)));
                return;
            }
            const size_t index = total++;
            if (!filter.kinds.empty() && !filter.kinds.count(ge->kind)) return;
            if (!InBox(filter, *ge)) return;
            ++matched;
            ++counts[ge->kind];
            if (ges.size() < filter.max) ges.push_back(ToJson(*ge, index));
        }
        size_t Total() const { return total; }
        // {ges: [{index, kind, points, hash, raw, params?}], total (every GE in
        // the export), matched (after box and kinds), returned, truncated,
        // counts: {kind: matched}, note, unparsed? {lines, examples}}.
        Json Result() const
        {
            Json counted = Json::object();
            for (const auto& [kind, n] : counts) counted[kind] = n;
            Json out{{"ges", ges}, {"total", total}, {"matched", matched}, {"returned", ges.size()}, {"truncated", matched > ges.size()}, {"counts", counted}, {"note", kIndexNote}};
            if (unparsed) out["unparsed"] = {{"lines", unparsed}, {"examples", examples}};
            return out;
        }
    private:
        Filter filter;
        bool first = true;
        std::vector<std::string> blocks;
        size_t total = 0, matched = 0, unparsed = 0;
        std::map<std::string, size_t> counts;
        Json ges = Json::array();
        std::vector<std::string> examples;
    };

    // A whole export at once (tests, and stand-in editors).
    inline Json Scan(std::string_view text, const Json& args = Json::object())
    {
        Scanner scanner(ReadFilter(args));
        while (!text.empty())
        {
            const auto end = text.find('\n');
            scanner.Line(text.substr(0, end));
            text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
        }
        return scanner.Result();
    }
}
