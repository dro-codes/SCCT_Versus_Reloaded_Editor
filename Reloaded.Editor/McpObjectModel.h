#pragma once
// object.inspect, object.set and mapsettings.get/set's pure part
// (McpLifecycle.cpp runs them): which loaded objects the bridge may write,
// where the map's settings live and why they may not be there yet, and a
// change made ready for the engine against the values and schema just read.
// Engine-free and Windows-free, so the tests compile it alone.
#include "McpBridgeModel.h"
#include "McpSafetyModel.h"
#include "MagicEventModel.h"
#include "CrashRecoveryModel.h"
#include "SaveBackupModel.h"
#include <cmath>
#include <string>
#include <vector>

namespace Mcp::Objects
{
    using Json = Workflow::Json;
    using Safety::Refusal;
    using Safety::Fold;

    // ------------------------------------------------------------- objects --

    // The outermost package of an object's full path (Package.Group.Name):
    // the engine finds an object by its whole path, so its first part is the
    // package it lives in. "" when the path names no object in a package.
    inline std::string Package(const std::string& path)
    {
        const auto dot = path.find('.');
        if (dot == std::string::npos || dot == 0 || dot + 1 >= path.size()) return {};
        return path.substr(0, dot);
    }
    // Objects object.set may write: those in MyLevel (the map itself) and in
    // the map's own packages, <Map>_<name>, <Map>-i (Map Settings and the
    // interface textures) and Amb_<Map> (its sounds), never a stock one,
    // which every map shares. <Map> itself would be the map's file loaded as
    // a package, not the open map.
    inline Refusal ObjectRefusal(const std::string& path, const std::string& stem)
    {
        const auto package = Package(path);
        if (path.size() > 400 || package.empty() || path.find_first_of("\r\n\"'") != std::string::npos)
            return Safety::Invalid("Name the object in full, Package.Group.Name, as assets.search lists it (such as " + (stem.empty() ? std::string("<Map>") : stem) +
                                   "_TXT.Walls.Brick): \"" + path.substr(0, 400) + "\".");
        if (Fold(package) == "mylevel") return {};
        if (stem.empty())
            return Safety::Refuse("Save the map first (map.save with a name such as \"NEWD.sdc\"): its own packages are named after its file, so before then only objects in MyLevel are "
                                  "the map's, and " + package + " is not.", "unsaved_map");
        if (Bridge::MapOwnedPackage(package, stem) && Fold(package) != Fold(stem)) return {};
        return Safety::Refuse(path + " is in " + package + ", not one of the map's own packages (MyLevel, " + stem + "_<name>, " + stem + "-i, Amb_" + stem +
                                  "): a stock package is shared by every map and is never written over the bridge.", "not_map_owned");
    }
    // How a change to an object in the package is kept: the map save writes
    // MyLevel and <Map>-i (SAVEMAPPROP), package.save a <Map>_<name>.
    inline std::string SaveHint(const std::string& package, const std::string& stem)
    {
        const auto p = Fold(package);
        if (p == "mylevel") return "map.save (MyLevel is the map itself)";
        if (!stem.empty() && p == Fold(stem + "-i")) return "map.save (it writes Packages\\Textures\\" + stem + "-i.utc)";
        if (!stem.empty() && p == Fold("amb_" + stem)) return "the Sound Browser's save (package.save writes texture and static mesh packages only)";
        return "package.save {package: \"" + package + "\"}";
    }

    // -------------------------------------------------------- Map Settings --

    // The map's settings object, an SMapSettings named MapSettings in its
    // interface package, <Map>-i, which the map save writes to
    // Packages\Textures\<Map>-i.utc.
    inline std::string SettingsPackage(const std::string& stem) { return stem + "-i"; }
    inline std::string SettingsPath(const std::string& stem) { return SettingsPackage(stem) + ".MapSettings"; }
    // What a person does when the bridge cannot reach them (the wiki's
    // map-settings page).
    inline Json SettingsSteps()
    {
        return Json::array({
            "If the map is new, save it (map.save), then exit the editor and open the map again (editor_restart): Map Settings stay unavailable on a new map until then.",
            "Right-click empty space in a viewport (easiest in Wireframe) and choose Map Settings.",
            "Set the values: MapName in capitals; | starts a new line; Modes[i] and ModesStrings[i] index-aligned (GameModeId GM_Multi for Story, GM_DiskHunt, GM_DeathMatch); RespawnTime 5-15, SpiesLives and SentriesLives 0-10, TimeLimit 0-20.",
            "Save the map: the editor writes the settings into Packages\\Textures\\<Map>-i.utc."});
    }
    // Why the open map has no settings of its own to load: mapFile is its
    // file ("" before its first save), stem that file's name. An autosave,
    // Play Level's copy or a kept backup is not the map's own file, so the
    // <name>-i it names is not the map's; and LOADMAPPROP is handed the name
    // in quotes, as File > Open hands it.
    inline Refusal SettingsFileRefusal(const std::string& mapFile, const std::string& stem)
    {
        if (mapFile.empty() || stem.empty())
            return Safety::Refuse("The map has no file yet, and its Map Settings live in the package named after it (<Map>-i). Save it (map.save with a name such as \"NEWD.sdc\"), "
                                  "then exit and reopen the editor (editor_restart) so the editor makes them.", "unsaved_map");
        if (Sessions::IsAutosaveName(mapFile) || SaveBackups::IsPlayLevelName(mapFile) || SaveBackups::IsBackupPath(mapFile))
            return Safety::Refuse("The open map is " + stem + ", an autosave, Play Level copy or kept backup, whose Map Settings are not the map's. Save it under the map's own name "
                                  "(map.save {path}), then exit and reopen the editor (editor_restart).", "unsaved_map");
        if (stem.find_first_of(" \t\"'") != std::string::npos || stem.find_first_of("\r\n") != std::string::npos)
            return Safety::Refuse("The map's file name " + stem + " has spaces or quotes, which the editor's console cannot hand on to load its Map Settings. Save it under a name of "
                                  "letters, digits and underscores (map.save {path}), then exit and reopen the editor (editor_restart).", "unsaved_map");
        return {};
    }
    // Why what the editor has at exactly SettingsPath(stem), after
    // LOADMAPPROP, is not the map's settings: found is null when nothing is
    // there, else {path, class, outer, lineage} (the class names, most
    // derived first). The path is the rule, never the class: every map's
    // settings are SMapSettings.
    inline Refusal SettingsRefusal(const std::string& stem, const Json& found)
    {
        const auto path = SettingsPath(stem);
        if (found.is_null())
            return Safety::Refuse(SettingsPackage(stem) + " has no MapSettings yet, so the map has no Map Settings to read or write. The editor makes them when a saved map is opened: "
                                  "if the map is new, save it, exit and reopen the editor (editor_restart, as the wiki's map-settings page says), or ask the user to open Map Settings "
                                  "once (right-click empty viewport space > Map Settings); then try again.", "no_map_settings");
        const auto text = [&](const char* key) { return found.is_object() && found.contains(key) && found.at(key).is_string() ? found.at(key).get<std::string>() : std::string(); };
        bool settings = false;
        if (found.is_object() && found.contains("lineage") && found.at("lineage").is_array())
            for (const auto& name : found.at("lineage")) settings = settings || (name.is_string() && Fold(name.get<std::string>()) == "smapsettings");
        if (Fold(text("path")) != Fold(path) || Fold(text("outer")) != Fold(SettingsPackage(stem)) || !settings)
            return Safety::Refuse(path + " is " + (text("class").empty() ? std::string("not an object") : "a " + text("class")) + " in " + (text("outer").empty() ? std::string("no package") : text("outer")) +
                                      ", not the map's SMapSettings in " + SettingsPackage(stem) + ". Ask the user to check it in the editor (right-click empty viewport space > Map Settings).",
                                  "no_map_settings");
        return {};
    }

    // ------------------------------------------------------------- changes --

    // A name in an object, any case, as the engine's Property finds it.
    inline const Json* Named(const Json& object, const std::string& name, std::string* exact = nullptr)
    {
        if (!object.is_object()) return nullptr;
        if (const auto it = object.find(name); it != object.end()) { if (exact) *exact = name; return &*it; }
        for (auto it = object.begin(); it != object.end(); ++it)
            if (Fold(it.key()) == Fold(name)) { if (exact) *exact = it.key(); return &it.value(); }
        return nullptr;
    }
    // A leaf as the engine's text import reads it: numbers and true/false as
    // text (a flag's 1 or 0, as the wiki writes bClimbable, as True or
    // False), and plain text given to a text property quoted, as
    // object.inspect shows one ("\"BLUE\"").
    inline Json Leaf(const Json& schema, const Json& value)
    {
        const auto kind = schema.value("kind", std::string());
        Json out = value;
        if (value.is_boolean()) out = value.get<bool>() ? "True" : "False";
        else if (value.is_number())
        {
            const auto v = value.get<double>();
            out = value.is_number_float() && std::isfinite(v) && std::floor(v) == v && std::abs(v) < 1e15 ? std::to_string(static_cast<long long>(v)) : value.dump();
        }
        if (kind == "BoolProperty" && (out == "1" || out == "0")) return out == "1" ? "True" : "False";
        if (kind == "StrProperty" && out.is_string())
        {
            const auto parsed = Json::parse(out.get<std::string>(), nullptr, false);
            if (parsed.is_discarded() || !parsed.is_string()) return Json(out.get<std::string>()).dump();
        }
        return out;
    }
    // A value in the schema's shape. A struct given some of its fields keeps
    // the rest from the value at the same place (current), else takes the
    // field's default; each one filled is listed in filled, by where.
    inline Json Complete(const Json& schema, const Json& value, const Json& current, const std::string& where, std::vector<std::string>& filled)
    {
        const auto kind = schema.value("kind", std::string());
        if (kind == "ArrayProperty" || kind == "FixedArray")
        {
            if (!value.is_array()) throw std::runtime_error(where + " is a list.");
            Json out = Json::array();
            for (size_t i = 0; i < value.size(); ++i)
                out.push_back(Complete(schema.at("inner"), value[i], current.is_array() && i < current.size() ? current[i] : Json(), where + "[" + std::to_string(i) + "]", filled));
            return out;
        }
        if (kind == "StructProperty")
        {
            if (!value.is_object()) throw std::runtime_error(where + " is an object of its fields.");
            const auto& fields = schema.at("fields");
            for (auto it = value.begin(); it != value.end(); ++it)
                if (!Named(fields, it.key()))
                {
                    std::string names;
                    for (auto f = fields.begin(); f != fields.end(); ++f) names += (names.empty() ? "" : ", ") + f.key();
                    throw std::runtime_error(where + " has no field " + it.key() + " (its fields: " + names + ").");
                }
            Json out = Json::object();
            for (auto f = fields.begin(); f != fields.end(); ++f)
            {
                const auto* given = Named(value, f.key());
                const auto* had = Named(current, f.key());
                if (given) out[f.key()] = Complete(f.value(), *given, had ? *had : Json(), where + "." + f.key(), filled);
                else
                {
                    out[f.key()] = had ? *had : Workflow::Magic::Default(f.value());
                    filled.push_back(where + "." + f.key());
                }
            }
            return out;
        }
        return Leaf(schema, value);
    }
    // The change object.set and mapsettings.set write, ready for the engine:
    // each property named as the object has it, completed and checked against
    // the schema object.inspect read (snapshot: {values, schema,
    // unavailable}); before holds the values it replaces. Throws
    // Bridge::Error (invalid) naming the property.
    struct Prepared
    {
        Json changes = Json::object(), before = Json::object();
        std::vector<std::string> filled;
    };
    inline Prepared Prepare(const Json& snapshot, const Json& properties, const std::string& path)
    {
        if (!properties.is_object() || properties.empty())
            throw Bridge::Error(Bridge::Code::Invalid, "Give the properties to set, {name: value}, as object.inspect lists them.");
        const auto& schema = snapshot.at("schema");
        const auto& values = snapshot.at("values");
        const auto unavailable = snapshot.value("unavailable", Json::object());
        Prepared out;
        for (auto it = properties.begin(); it != properties.end(); ++it)
        {
            std::string name;
            const auto* field = Named(schema, it.key(), &name);
            if (!field)
            {
                std::string why;
                if (const auto* reason = Named(unavailable, it.key(), &name)) why = name + " cannot be read or written over the bridge: " + (reason->is_string() ? reason->get<std::string>() : reason->dump());
                else
                {
                    std::string names;
                    size_t n = 0;
                    for (auto f = schema.begin(); f != schema.end() && n < 60; ++f, ++n) names += (names.empty() ? "" : ", ") + f.key();
                    why = path + " has no editable property " + it.key() + (names.empty() ? std::string(".") : " (its editable properties: " + names + (schema.size() > n ? ", ..." : "") + ").");
                }
                throw Bridge::Error(Bridge::Code::Invalid, why);
            }
            if (out.changes.contains(name)) throw Bridge::Error(Bridge::Code::Invalid, name + " is given twice.");
            const auto* had = Named(values, name);
            try
            {
                auto value = Complete(*field, it.value(), had ? *had : Json(), name, out.filled);
                Workflow::Magic::Validate(*field, value);
                out.changes[name] = std::move(value);
            }
            catch (const Bridge::Error&) { throw; }
            catch (const std::exception& e)
            {
                const std::string message = e.what();
                throw Bridge::Error(Bridge::Code::Invalid, message.rfind(name, 0) == 0 ? message : name + ": " + message);
            }
            out.before[name] = had ? *had : Json();
        }
        return out;
    }
    // The first property whose value no longer matches what the caller read
    // (before: object.inspect's values, all of them or only those it
    // changes): "" when none has changed.
    inline std::string Changed(const Json& values, const Json& before)
    {
        if (!before.is_object()) return {};
        for (auto it = before.begin(); it != before.end(); ++it)
        {
            const auto* now = Named(values, it.key());
            if (!now || *now != it.value()) return it.key();
        }
        return {};
    }
    // object.set's and mapsettings.set's reply: what was (or, in a dry run,
    // would be) written and what it replaced. Undo may not reach an asset's
    // properties, so revert is the call that puts them back.
    inline Json Outcome(const std::string& op, const std::string& path, const Prepared& prepared, const Json& values, bool dryRun, const std::string& save)
    {
        Json names = Json::array();
        for (auto it = prepared.changes.begin(); it != prepared.changes.end(); ++it) names.push_back(it.key());
        std::string list;
        for (const auto& name : names) list += (list.empty() ? "" : ", ") + name.get<std::string>();
        Json result{{"path", path}, {"before", prepared.before}, {"filled", prepared.filled}};
        if (dryRun)
        {
            result["dryRun"] = true;
            result["changes"] = prepared.changes;
            result["note"] = "Checked against " + path + " as it is now: sets " + list + " on apply; nothing was changed.";
            return result;
        }
        Json after = Json::object();
        for (auto it = prepared.changes.begin(); it != prepared.changes.end(); ++it)
        {
            const auto* now = Named(values, it.key());
            after[it.key()] = now ? *now : it.value();
        }
        result["after"] = after;
        result["revert"] = op == "mapsettings.set" ? Json{{"op", op}, {"args", {{"changes", prepared.before}}}} : Json{{"op", op}, {"args", {{"path", path}, {"properties", prepared.before}}}};
        result["note"] = "Set " + list + " in memory. Edit > Undo may not reach an asset's properties: revert is the call that puts them back. Keep the change with " + save + ".";
        return result;
    }
}
