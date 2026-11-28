#pragma once
// What map_query says about the editor's analysis ops (their replies are
// written by Reloaded.Editor/McpAnalysisModel.h): a paragraph each for
// lightshadow.scan (what:"stealth"), reach.run / reach.status
// (what:"reachability") and renderbudget.scan (what:"performance"), and
// whether a reachability run still needs another call. The numbers are the
// editor's measurements, repeated, not judged. Engine-free; the server's
// tests (tests/McpServerTests.cpp) check it.
#include "../Reloaded.Editor/WorkflowModel.h"
#include <cmath>
#include <string>

namespace Mcp::AnalysisReport
{
    using Json = Workflow::Json;

    inline double Num(const Json& j, const char* key) { return j.is_object() && j.contains(key) && j.at(key).is_number() ? j.at(key).get<double>() : 0; }
    inline std::string Str(const Json& j, const char* key) { return j.is_object() && j.contains(key) && j.at(key).is_string() ? j.at(key).get<std::string>() : std::string(); }
    inline const Json& Field(const Json& j, const char* key)
    {
        static const Json none;
        return j.is_object() && j.contains(key) ? j.at(key) : none;
    }
    // 1234567 -> "1,234,567".
    inline std::string Thousands(double value)
    {
        const long long n = std::llround(value);
        std::string digits = std::to_string(n < 0 ? -n : n), out;
        for (size_t i = 0; i < digits.size(); ++i)
        {
            if (i && (digits.size() - i) % 3 == 0) out += ',';
            out += digits[i];
        }
        return (n < 0 ? "-" : "") + out;
    }
    inline std::string Tenth(double value)
    {
        const long long tenths = std::llround(value * 10);
        return std::to_string(tenths / 10) + "." + std::to_string((tenths < 0 ? -tenths : tenths) % 10);
    }
    inline std::string Place(const Json& at)
    {
        if (!at.is_array() || at.size() != 3) return "?";
        return "[" + Thousands(at[0].get<double>()) + ", " + Thousands(at[1].get<double>()) + ", " + Thousands(at[2].get<double>()) + "]";
    }
    inline std::string Notes(const Json& notes)
    {
        std::string out;
        if (notes.is_array())
            for (const auto& note : notes) if (note.is_string()) out += " " + note.get<std::string>();
        return out;
    }

    // ------------------------------------------------ lightshadow.scan
    inline std::string Stealth(const Json& scan)
    {
        const auto& s = Field(scan, "settings");
        const auto& percent = Field(scan, "percent");
        std::string text = "Light and Shadow estimate at chest height " + Thousands(Num(s, "chestHeight")) + " (patches of " + Thousands(Num(s, "patchSize")) +
                           " units; hidden below " + Thousands(Num(s, "hiddenBelow")) + ", exposed from " + Thousands(Num(s, "exposedFrom")) + " of 255): " +
                           Thousands(Num(scan, "patches")) + " floor patches over " + Thousands(Num(Field(scan, "area"), "total")) + " square units, " +
                           Tenth(Num(percent, "hidden")) + "% hidden, " + Tenth(Num(percent, "partial")) + "% partly visible, " + Tenth(Num(percent, "exposed")) + "% exposed.";
        // The zone with the largest exposed share among those of any size.
        const Json* worst = nullptr;
        for (const auto& zone : Field(scan, "zones"))
            if (Num(zone, "patches") >= 16 && (!worst || Num(Field(zone, "percent"), "exposed") > Num(Field(*worst, "percent"), "exposed"))) worst = &zone;
        if (worst && Field(scan, "zones").size() > 1)
            text += " Most exposed zone: " + Str(*worst, "name") + " (" + Tenth(Num(Field(*worst, "percent"), "exposed")) + "% of " + Thousands(Num(*worst, "patches")) + " patches).";
        for (const char* band : {"exposed", "hidden"})
        {
            const auto& largest = Field(Field(Field(scan, "regions"), band), "largest");
            if (!largest.is_array() || largest.empty()) continue;
            const auto& r = largest[0];
            text += std::string(" Largest ") + band + " region: " + Thousands(Num(r, "patches")) + " patches (" + Thousands(Num(r, "area")) + " square units) around " +
                    Place(Field(r, "centroid")) + " in " + Str(r, "zoneName") + ".";
        }
        return text + Notes(Field(scan, "notes"));
    }

    // ------------------------------------------------- reach.status
    // Done for the map as it is: nothing more to wait for.
    inline bool ReachDone(const Json& status) { return Str(status, "status") == "done" && Field(status, "stale") != true; }
    inline std::string Reach(const Json& status)
    {
        const auto state = Str(status, "status");
        const auto& teams = Field(status, "teams");
        std::string counts;
        for (const char* team : {"spy", "merc"})
        {
            if (!teams.is_object() || !teams.contains(team)) continue;
            const auto& t = teams.at(team);
            counts += (counts.empty() ? "" : ", ") + std::string(team == std::string("spy") ? "spies " : "mercs ") + Thousands(Num(t, "cells")) + " cells (" +
                      Thousands(Num(t, "area")) + " square units)" + (Field(t, "truncated") == true ? ", stopped at MaxCells" : "");
        }
        const auto run = "run " + Thousands(Num(status, "run"));
        if (state == "running")
            return "Reachability " + run + " is working it out on a " + Thousands(Num(status, "cell")) + "-unit grid: " + (counts.empty() ? std::string("no cells yet") : counts) +
                   " so far, " + Tenth(Num(status, "seconds")) + " s in. It goes on in the editor between calls: call map_query what \"reachability\" again in a few seconds.";
        if (state != "done")
            return "Reachability is not worked out" + (Str(status, "message").empty() ? std::string(".") : ": " + Str(status, "message"));
        std::string text = "Reachability on foot (" + run + ", " + Thousands(Num(status, "cell")) + "-unit grid, " + Tenth(Num(status, "seconds")) + " s): " + counts + ".";
        if (Field(status, "stale") == true) text += " The map changed since; call again for a fresh run.";
        auto names = [](const Json& list, bool team)
        {
            std::string out;
            size_t n = 0;
            for (const auto& row : list)
            {
                if (++n > 8) { out += ", ..."; break; }
                auto actor = Str(row, "actor");
                if (const auto dot = actor.rfind('.'); dot != std::string::npos) actor = actor.substr(dot + 1);
                out += (out.empty() ? "" : ", ") + actor + (team ? " (" + std::string(Str(row, "team") == "spy" ? "spies" : "mercs") + ")" : std::string());
            }
            return out;
        };
        const auto& unreachable = Field(status, "unreachable");
        const auto& starts = Field(status, "starts");
        const auto& pickups = Field(status, "pickups");
        text += unreachable.is_array() && !unreachable.empty() ? " Objectives out of reach: " + names(unreachable, true) + "." : std::string(" Every objective is within reach.");
        if (starts.is_array() && !starts.empty()) text += " Starts that reach nothing: " + names(starts, false) + ".";
        if (pickups.is_array() && !pickups.empty()) text += " Pickups out of reach: " + names(pickups, false) + ".";
        for (const auto& note : Field(status, "notes")) if (note.is_string()) text += " " + note.get<std::string>();
        return text + " " + Str(status, "notModelled");
    }

    // --------------------------------------------- renderbudget.scan
    inline std::string Performance(const Json& scan)
    {
        const auto& map = Field(scan, "map");
        std::string text = "Render Budget: " + Thousands(Num(scan, "zonesOver")) + " of " + Thousands(Num(scan, "zonesTotal")) +
                           " zones over the RE+ guideline (the densest zone of any shipped Versus map). The map: " + Thousands(Num(map, "staticMeshes")) + " static meshes, " +
                           Thousands(Num(map, "triangles")) + " triangles (" + Thousands(Num(map, "bspTriangles")) + " BSP), " + Thousands(Num(map, "materials")) + " materials.";
        const auto& limits = Field(Field(scan, "guidelines"), "perZone");
        std::string over;
        size_t listed = 0;
        for (const auto& zone : Field(scan, "zones"))
        {
            if (Str(zone, "status") != "over") continue;
            if (++listed > 6) { over += "; ..."; break; }
            std::string metrics;
            for (const auto& m : Field(zone, "over"))
                if (m.is_string())
                {
                    const auto key = m.get<std::string>();
                    metrics += (metrics.empty() ? "" : ", ") + key + " " + Thousands(Num(Field(zone, "totals"), key.c_str())) + " of " + Thousands(Num(limits, key.c_str()));
                }
            over += (over.empty() ? "" : "; ") + Str(zone, "name") + " (" + metrics + ")";
        }
        if (!over.empty()) text += " Over: " + over + ".";
        std::string meshes;
        const auto& rows = Field(Field(scan, "meshes"), "rows");
        for (size_t i = 0; rows.is_array() && i < rows.size() && i < 3; ++i)
            meshes += (meshes.empty() ? "" : ", ") + Str(rows[i], "mesh") + " (" + Thousands(Num(rows[i], "copies")) + " x " + Thousands(Num(rows[i], "trianglesEach")) + " triangles)";
        if (!meshes.empty()) text += " Costliest meshes in " + Str(scan, "meshesScope") + ": " + meshes + ".";
        if (const auto& view = Field(scan, "view"); view.is_object())
        {
            text += " From " + Str(Field(view, "camera"), "name") + ": ";
            text += Field(view, "allZones") == true ? std::string("the camera is outside every zone, so nothing is culled by portals; ")
                                                   : Thousands(static_cast<double>(Field(view, "zones").size())) + " zones visible; ";
            text += Thousands(Num(Field(view, "totals"), "triangles")) + " triangles drawn, " + Tenth(Num(view, "percentOfMap")) + "% of the map.";
        }
        return text;
    }
}
