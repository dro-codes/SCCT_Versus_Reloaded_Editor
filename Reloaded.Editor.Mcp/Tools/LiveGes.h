#pragma once
// The open map's geometric events for the tools that read them (map_query
// what "ges", geometric_events, map_validate, plan_render and
// view_screenshot's overlay): ge.scan, every GE of the map as its MAP EXPORT
// holds it, stock and placed by hand, with Map Design's records laid over it;
// or, from an editor older than ge.scan, ge.list's records alone. Nothing
// here deletes a GE: ge.delete acts on the user's GE-mode selection and is
// only ever asked for by name (workflow_request).
#include "Common.h"
#include "../GeometricEventModel.h"
#include "../../Reloaded.Editor/McpGeScanModel.h"

namespace Mcp::Tools
{
    // args: ge.scan's {box, kinds, max}. design: lay ge.list's records over
    // the scan (Ge::Merge). The result is ge.scan's ({ges, total, matched,
    // returned, truncated, counts, note, timing}) with source "ge.scan", or
    // the records in the same shape with source "ge.list" and partial true.
    inline Json LiveGes(ToolContext& c, const Json& args = Json::object(), bool design = true)
    {
        auto keep = [](const Bridge::Error& e) { return e.code == Bridge::Code::NotConnected || e.code == Bridge::Code::Busy || e.code == Bridge::Code::Timeout; };
        Json scan;
        try { scan = Call(c, "ge.scan", args, {}, false, 600000); }
        catch (const Bridge::Error& e)
        {
            if (e.reason != "unknown_op") throw;
            // An editor without ge.scan: Map Design's records, filtered alike.
            const auto filter = GeScan::ReadFilter(args);
            const auto listed = Call(c, "ge.list");
            const Json& records = listed.is_object() && listed.contains("elements") ? listed.at("elements") : listed;
            Json ges = Json::array(), counts = Json::object();
            size_t total = 0, matched = 0;
            static const Json none = Json::array();
            for (const auto& record : records.is_array() ? records : none)
            {
                const auto shape = Ge::ShapeOf(record);
                if (!shape.kind) continue;
                ++total;
                GeScan::Ge ge{shape.kind->command, shape.points, {}, record.value("command", std::string())};
                if ((!filter.kinds.empty() && !filter.kinds.count(ge.kind)) || !GeScan::InBox(filter, ge)) continue;
                ++matched;
                counts[ge.kind] = counts.value(ge.kind, 0) + 1;
                if (ges.size() >= filter.max) continue;
                Json entry{{"kind", ge.kind}, {"points", record.at("points")}, {"raw", ge.raw}, {"design", {{"kind", record.value("kind", std::string())}}}};
                if (record.contains("members")) entry["design"]["members"] = record.at("members");
                ges.push_back(entry);
            }
            return {{"source", "ge.list"}, {"partial", true}, {"ges", ges}, {"total", total}, {"matched", matched}, {"returned", ges.size()}, {"truncated", matched > ges.size()},
                    {"counts", counts},
                    {"note", "This editor has no ge.scan (an older RE+), so only the GEs Map Design recorded are listed, not the map's stock or hand-placed ones."}};
        }
        if (!scan.is_object()) throw std::runtime_error("ge.scan answered with something other than {ges, total, counts}.");
        scan["source"] = "ge.scan";
        if (design)
            try { scan = Ge::Merge(scan, Call(c, "ge.list")); }
            catch (const Bridge::Error& e) { if (keep(e)) throw; }
            catch (const std::exception&) {}
        return scan;
    }
    // "5 ledge (LG), 1 pipe (PIPE)" from ge.scan's counts.
    inline std::string GeCounts(const Json& counts)
    {
        std::vector<std::string> parts;
        if (counts.is_object())
            for (auto it = counts.begin(); it != counts.end(); ++it)
            {
                const auto* kind = Ge::Find(it.key());
                parts.push_back(std::to_string(it.value().is_number() ? it.value().get<size_t>() : 0) + " " + (kind ? std::string(kind->spec) + " (" + it.key() + ")" : it.key()));
            }
        return Join(parts);
    }
    // One line for a LiveGes result: how many GEs, of which kinds, from where.
    inline std::string GeSummary(const Json& ges)
    {
        const auto total = ges.value("total", size_t{0}), matched = ges.value("matched", total), returned = ges.value("returned", size_t{0});
        std::string text = ges.value("source", std::string()) == "ge.list" ? "Map Design recorded " + Count(total, "GE") : "The map has " + Count(total, "GE");
        if (matched != total) text += ", " + std::to_string(matched) + " in the box and kinds asked for";
        if (matched) text += ": " + GeCounts(ges.value("counts", Json::object()));
        text += ".";
        if (ges.value("truncated", false)) text += " Showing the first " + std::to_string(returned) + ": narrow with box or kinds, or raise the limit.";
        if (ges.contains("designRecords")) text += " Map Design placed " + std::to_string(ges.at("designRecords").value("matched", size_t{0})) + " of them (design).";
        if (ges.contains("designRecords") && ges.at("designRecords").contains("missing"))
        {
            const auto missing = ges.at("designRecords").at("missing").size();
            text += " " + Count(missing, "Map Design record") + (missing == 1 ? " matches" : " match") + " no GE in the map (deleted or undone since).";
        }
        return text;
    }
}
