#include "pch.h"
#undef min
#undef max
#include "McpOps.h"
#include "McpBridge.h"
#include "McpBridgeModel.h"
#include "McpSafetyModel.h"
#include "McpRecoverModel.h"
#include "McpObjectModel.h"
#include "McpGeScanModel.h"
#include "McpEditor.h"
#include "WorkflowEditor.h"
#include "WorkflowTools.h"
#include "EditorExtras.h"
#include "RebuildAllMaps.h"
#include "LevelSnapshot.h"
#include "MapCheck.h"
#include "MapCheckModel.h"
#include "LightingBudget.h"
#include "LightShadowMap.h"
#include "Reachability.h"
#include "RenderBudget.h"
#include "MinimapWindow.h"
#include "SoundBrowser.h"
#include "LightmapFix.h"
#include "MapRecovery.h"
#include "MapRecoveryUi.h"
#include "MapPackage.h"
#include "MapAuthoringModel.h"
#include "SaveBackupModel.h"
#include "CrashRecoveryModel.h"
#include "UnsavedChangesModel.h"
#include "Version.h"
#include "logger.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

// The ops of McpOps.h that open, save, recover and build maps, take pictures
// of the viewports, run the checks and write the map's packages: what the File
// and Build menus (Recover Compiled Map among them), Level Snapshot, Map Check, Lighting Budget, Generate Minimap,
// the Static Mesh Browser's import, Export Map to OBJ and the Sound Browser's Build UAS do,
// without their dialogs, what Map Design keeps of the map, the properties of
// objects that are not actors (Map Settings among them), and the Light and
// Shadow Map, Reachability Map and Render Budget as measurements. Every handler
// runs on the editor's UI thread with the whole request, {"op", ...args}.
namespace McpOps
{
namespace
{
    namespace Editor = Workflow::Editor;
    namespace Bridge = Mcp::Bridge;
    namespace Safety = Mcp::Safety;
    namespace GeScan = Mcp::GeScan;
    namespace fs = std::filesystem;

    [[noreturn]] void Invalid(const std::string& message) { throw Bridge::Error(Bridge::Code::Invalid, message); }
    [[noreturn]] void Refuse(const std::string& message, const std::string& reason, const Json& details = Json())
    {
        throw Bridge::Error(Bridge::Code::Refused, message, reason, details);
    }

    std::string Lower(std::string text)
    {
        std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return text;
    }
    bool Same(const std::string& a, const std::string& b) { return Lower(a) == Lower(b); }

    // Engine text is ANSI; JSON must be UTF-8 or the reply cannot be written.
    bool ValidUtf8(const std::string& text)
    {
        for (size_t i = 0; i < text.size();)
        {
            const auto c = static_cast<unsigned char>(text[i]);
            const size_t length = c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : (c >> 3) == 0x1E ? 4 : 0;
            if (!length || (length > 1 && c < 0xC2) || i + length > text.size()) return false;
            for (size_t k = 1; k < length; ++k)
                if ((static_cast<unsigned char>(text[i + k]) & 0xC0) != 0x80) return false;
            i += length;
        }
        return true;
    }
    std::string Utf8(const std::string& text)
    {
        if (ValidUtf8(text)) return text;
        const int wide = MultiByteToWideChar(CP_ACP, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
        if (wide <= 0) return MapCheck::Utf8(text);
        std::wstring buffer(static_cast<size_t>(wide), L'\0');
        MultiByteToWideChar(CP_ACP, 0, text.data(), static_cast<int>(text.size()), buffer.data(), wide);
        const int bytes = WideCharToMultiByte(CP_UTF8, 0, buffer.data(), wide, nullptr, 0, nullptr, nullptr);
        if (bytes <= 0) return MapCheck::Utf8(text);
        std::string out(static_cast<size_t>(bytes), '\0');
        WideCharToMultiByte(CP_UTF8, 0, buffer.data(), wide, out.data(), bytes, nullptr, nullptr);
        return out;
    }
    void Clean(Json& value)
    {
        if (value.is_string())
        {
            const auto& text = value.get_ref<const std::string&>();
            if (!ValidUtf8(text)) value = Utf8(text);
        }
        else if (value.is_array()) for (auto& item : value) Clean(item);
        else if (value.is_object())
        {
            bool keys = true;
            for (auto it = value.begin(); it != value.end(); ++it) { Clean(it.value()); if (!ValidUtf8(it.key())) keys = false; }
            if (!keys)
            {
                Json fixed = Json::object();
                for (auto it = value.begin(); it != value.end(); ++it) fixed[Utf8(it.key())] = std::move(it.value());
                value = std::move(fixed);
            }
        }
    }
    // Paths come from the engine and std::filesystem in the ANSI code page.
    std::string Text(const fs::path& path)
    {
        try { return Utf8(path.string()); }
        catch (const std::exception&) { return Workflow::Authoring::Utf8Text(path); }
    }

    // Every handler's result and message reach the pipe as UTF-8; a dry run
    // of an op that writes files or starts processes changes nothing.
    Handler Wrap(const char* op, Handler run, bool mutates)
    {
        return [op, run = std::move(run), mutates](const Json& request) -> Json
        {
            if (mutates && Current().dryRun)
                return {{"dryRun", true}, {"op", op}, {"note", "Runs on apply; nothing was changed."}};
            try
            {
                Json result = run(request);
                Clean(result);
                return result;
            }
            catch (const Bridge::Error& e) { throw Bridge::Error(e.code, Utf8(e.what()), e.reason, e.details); }
            catch (const nlohmann::json::exception& e) { throw Bridge::Error(Bridge::Code::Invalid, std::string(op) + ": " + Utf8(e.what())); }
            catch (const std::exception& e) { throw std::runtime_error(Utf8(e.what())); }
        };
    }
    // Reads, and ops that only say what the user must do instead, run in a
    // dry run too; the rest answer a dry run without touching anything.
    void Read(const char* op, Handler run) { Add(op, Wrap(op, std::move(run), false)); }
    void Write(const char* op, Handler run) { Add(op, Wrap(op, std::move(run), true)); }

    // editor.state as dll-core answers it, or the little this file can say.
    Json State()
    {
        if (const auto* state = Find("editor.state")) return (*state)({{"op", "editor.state"}});
        Json fallback{{"open", true}};
        try { fallback["mapFile"] = Editor::MapFile(); fallback["generation"] = Editor::MapGeneration(); fallback["dirty"] = EditorExtras::HasUnsavedChanges(); }
        catch (const std::exception&) {}
        return fallback;
    }
    // The workflow library carries a map's entry (Map Design pieces, views,
    // the MCP sidecar) to its new name when it next looks at the map; one of
    // its reads makes that happen now, before another map can be opened.
    void SyncLibrary()
    {
        if (const auto* read = Find("mcp.sidecar.get"))
            try { (*read)({{"op", "mcp.sidecar.get"}}); }
            catch (const std::exception& e) { Logger::log(std::string("MCP: the workflow library did not follow the save: ") + e.what()); }
    }

    fs::path Root() { return Editor::Directory().parent_path().parent_path(); }
    fs::path MapsEd() { return Root() / "Packages" / "MapsEd"; }
    // Editor::MapFile is UTF-8 (RE+ 2.7.1), so it is read as such.
    std::string MapStem()
    {
        const auto file = Editor::MapFile();
        return file.empty() ? std::string() : Workflow::Authoring::Utf8Text(Workflow::Authoring::Utf8Path(file).stem());
    }
    // The open map's file name, which its packages are named after.
    std::string NamedMap(const char* what)
    {
        const auto stem = MapStem();
        if (stem.empty())
            Refuse(std::string("Save the map first (map.save with a name such as \"NEWD.sdc\"): ") + what + " is named after the map's file.", "unsaved_map");
        return stem;
    }
    bool Unsaved()
    {
        try { return EditorExtras::HasUnsavedChanges(); }
        catch (const std::exception&) { return false; }
    }
    void RefuseUnsaved(const Json& q, const char* doing)
    {
        if (!q.value("discard", false) && Unsaved())
            Refuse(std::string("The open map has unsaved changes. Save it with map.save, or pass \"discard\": true to ") + doing + " and lose them.", "unsaved_changes");
    }

    // A map file named by a request (UTF-8): a bare name or one relative to
    // the game's folder ("Packages\\MapsEd\\NEWD.sdc") or a full path.
    fs::path MapPath(const std::string& text)
    {
        if (text.empty() || text.size() > 400) Invalid("Name the map file, such as \"NEWD.sdc\" (in Packages\\MapsEd) or a full path.");
        auto path = Workflow::Authoring::Utf8Path(text);
        if (path.is_relative())
        {
            const auto first = path.begin() != path.end() ? Lower(Text(*path.begin())) : std::string();
            path = (first == "packages" ? Root() : MapsEd()) / path;
        }
        return path.lexically_normal();
    }
    // The file as the editor's console is handed it: in full when the engine
    // can read that, else relative to System (the editor's current folder).
    // Checked as UTF-8: the ANSI form of a name the code page cannot hold
    // reads as question marks, which look like plain ASCII.
    std::string EnginePath(const fs::path& full)
    {
        const auto text = Workflow::Authoring::Utf8Text(full);
        if (Bridge::EngineSafePath(text)) return text;
        std::error_code error;
        const auto here = fs::current_path(error);
        if (!error)
        {
            const auto relative = full.lexically_relative(here);
            const auto shorter = Workflow::Authoring::Utf8Text(relative);
            if (!relative.empty() && Bridge::EngineSafePath(shorter) && (here / relative).lexically_normal() == full.lexically_normal()) return shorter;
        }
        Invalid("The editor cannot open " + Text(full) + " by name: its console reads plain ASCII paths without quotes. Use a file in a folder with such a path.");
    }
    // Where map.save may write: a .sdc in Packages\MapsEd, named in ASCII
    // letters, digits and underscores (the map's packages take the name).
    void CheckSaveTarget(const fs::path& file)
    {
        std::error_code error;
        const auto folder = MapsEd();
        if (!fs::is_directory(folder, error)) throw std::runtime_error("The game has no Packages\\MapsEd folder (" + Text(folder) + ").");
        if (!fs::equivalent(file.parent_path(), folder, error))
            Invalid("Maps are saved in Packages\\MapsEd, where the editor and Rebuild All Maps look for them, not " + Text(file.parent_path()) + ".");
        const auto name = Workflow::Authoring::Utf8Text(file.filename());
        const auto stem = Workflow::Authoring::Utf8Text(file.stem());
        if (Lower(Workflow::Authoring::Utf8Text(file.extension())) != ".sdc") Invalid("A map file ends in .sdc: " + name);
        if (stem.empty() || stem.size() > 60 || stem.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_") != std::string::npos)
            Invalid("A map's file name is ASCII letters, digits and underscores, with no spaces (its packages and loading screens are named after it; the wiki's convention is four letters and D, such as AquaD): " + name);
        if (Sessions::IsAutosaveName(name) || SaveBackups::IsPlayLevelName(name))
            Invalid(name + " is one of the editor's own files (Auto0-9 autosaves, Autoplay for Play Level); choose another name.");
    }

    // A package, group or asset name as the editor's console reads it.
    void Token(const std::string& value, const std::string& what)
    {
        if (value.empty() || value.size() > 63 || value.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_") != std::string::npos)
            Invalid(what + " is 1-63 ASCII letters, digits and underscores: \"" + value + "\".");
    }
    // The two kinds of package the bridge imports into (McpSafetyModel.h).
    using Safety::PackageKind;
    constexpr const PackageKind& kTextures = Safety::kTextures;
    constexpr const PackageKind& kMeshes = Safety::kMeshes;

    // Packages\<folder>\<file> as text when it exists, for the package rule.
    std::string ExistingPackageFile(const std::string& folder, const std::string& file)
    {
        std::error_code error;
        const auto path = Root() / "Packages" / folder / file;
        return fs::exists(path, error) ? Text(path) : std::string();
    }
    // A package the bridge may write: the map's own, <Map>_<anything>
    // (Safety::PackageRefusal says why the others are not).
    void CheckPackage(const std::string& package, const std::string& stem, const PackageKind& kind)
    {
        if (const auto refusal = Safety::PackageRefusal(package, stem, kind, ExistingPackageFile)) throw Bridge::Error(refusal.code, refusal.message, refusal.reason);
    }
    // The loaded asset of a kind at exactly this path, or null.
    Json AssetAt(const std::string& path, const char* kind)
    {
        const auto found = Editor::SearchAssets(kind, path, 50);
        const auto& assets = found.is_object() && found.contains("assets") ? found.at("assets") : found;
        if (assets.is_array())
            for (const auto& asset : assets)
                if (asset.is_object() && Same(asset.value("path", std::string()), path)) return asset;
        return Json();
    }
    // Whether the package holds assets of a kind in memory (its file was
    // loaded or something was imported into it).
    bool PackageLoaded(const std::string& package, const char* kind = "material")
    {
        auto found = Editor::SearchAssets(kind, package + ".", 50);
        const auto& assets = found.is_object() && found.contains("assets") ? found.at("assets") : found;
        const auto prefix = Lower(package + ".");
        if (assets.is_array())
            for (const auto& asset : assets)
            {
                const auto path = asset.is_object() ? asset.value("path", std::string()) : asset.is_string() ? asset.get<std::string>() : std::string();
                if (Lower(path).rfind(prefix, 0) == 0) return true;
            }
        return false;
    }
    // A mesh package with a file that nothing of is in memory is read first,
    // so an import joins what the file holds and package.save keeps it.
    // Whether it was read now.
    bool LoadMeshPackage(const std::string& package)
    {
        std::error_code error;
        const auto existing = Root() / "Packages" / kMeshes.folder / (package + kMeshes.extension);
        if (!fs::exists(existing, error) || PackageLoaded(package, kMeshes.assets) || PackageLoaded(package, kTextures.assets)) return false;
        std::string output;
        Editor::Exec("OBJ LOAD FILE=\"" + EnginePath(existing) + "\"", output);
        if (!PackageLoaded(package, kMeshes.assets) && !PackageLoaded(package, kTextures.assets))
            throw std::runtime_error("The editor did not load " + Text(existing) + ", so a mesh imported into " + package + " would replace what the file holds. Open the package in the Static Mesh Browser first.");
        return true;
    }
    // Which file package.save writes: the one the package already has, else
    // .usx for a package of static meshes and .utx for one of textures.
    const PackageKind& SaveKind(const std::string& package)
    {
        std::error_code error;
        if (fs::exists(Root() / "Packages" / kTextures.folder / (package + kTextures.extension), error)) return kTextures;
        if (fs::exists(Root() / "Packages" / kMeshes.folder / (package + kMeshes.extension), error)) return kMeshes;
        return PackageLoaded(package, kMeshes.assets) ? kMeshes : kTextures;
    }

    // Damage warnings a map load raises go into the reply, not a message box.
    std::vector<std::string>* collected = nullptr;
    void __cdecl Collect(const char* message)
    {
        try { if (collected && message && *message) collected->push_back(message); }
        catch (...) {}
    }
    struct Collecting
    {
        std::vector<std::string> lines;
        LightmapFix::DamageSink previous;
        Collecting() { collected = &lines; previous = LightmapFix::SetDamageSink(&Collect); }
        ~Collecting() { LightmapFix::SetDamageSink(previous); collected = nullptr; }
        Collecting(const Collecting&) = delete;
        Collecting& operator=(const Collecting&) = delete;
    };

    // ---------------------------------------------------------- map files --

    namespace Recover = Mcp::Recover;
    bool Exists(const fs::path& path)
    {
        std::error_code error;
        return fs::exists(path, error);
    }
    bool ExistsText(const std::string& path) { return Exists(Workflow::Authoring::Utf8Path(path)); }
    // The files a recovery into the map <stem> would write that exist already.
    Json TakenOutputs(const std::string& stem)
    {
        Json found = Json::array();
        for (const auto& path : Recover::MustBeFree(Recover::OutputsFor(Text(Root()), stem)))
            if (ExistsText(path)) found.push_back(path);
        return found;
    }
    // A destination for recovering the map <stem> that nothing uses yet, or "".
    std::string FreeDestination(const std::string& stem)
    {
        return Recover::FreeName(stem, [](const std::string& name) { return !TakenOutputs(name).empty(); });
    }

    // A compiled map (one in Packages\Maps, where every save also writes its
    // playable copy) holds cooked data: MAP LOAD reads it as source data and
    // loses alignment, so the editor cannot open it for editing. Nothing in
    // its package header tells a cooked map from a source map reliably, so
    // the folder decides; maps elsewhere open as before.
    void RefuseCompiled(const fs::path& file)
    {
        std::error_code error;
        const auto maps = Root() / "Packages" / "Maps";
        if (!Recover::CompiledMapPath(Text(file), Text(Root())) && !fs::equivalent(file.parent_path(), maps, error)) return;
        const auto stem = Text(file.stem());
        const auto source = MapsEd() / file.filename();
        Json details{{"path", Text(file)}};
        std::string message = Text(file) + " is a compiled map (Packages\\Maps), which the editor cannot open for editing: its cooked data does not load as a source map. ";
        if (Exists(source))
        {
            details["source"] = Text(source);
            message += "Packages\\MapsEd has a map of the same name, normally its editable source: open " + Text(source.filename()) + " (map.open, or map_file action \"open\"). ";
        }
        // Named both ways: map.recover's destination is map_recover's name.
        const auto spare = FreeDestination(stem);
        if (!spare.empty()) details["suggestion"] = spare;
        message += "To turn the compiled map itself into an editable one, recover it (map.recover, or the map_recover tool) with source \"" + stem + "\"" +
                   (spare.empty() ? std::string(".") : " and the new map's name \"" + spare + "\" (map.recover's destination, map_recover's name).");
        Refuse(message, "compiled_map", details);
    }

    Json NewMap(const Json& q)
    {
        RefuseUnsaved(q, "start a new map");
        const auto previous = Editor::MapOpened().generation;
        if (!Editor::Exec("MAP NEW")) throw std::runtime_error("The editor refused MAP NEW; the open map is unchanged.");
        if (Editor::MapOpened().generation == previous) throw std::runtime_error("The editor did not start a new map; the open map is unchanged.");
        Editor::SetMapFile("");
        Editor::Redraw();
        return State();
    }

    Json OpenMap(const Json& q)
    {
        const auto text = q.at("path").get<std::string>();
        auto file = MapPath(text);
        std::error_code error;
        // A bare name ("AquaD") is a .sdc in Packages\MapsEd, as map.recover
        // reads one; when only Packages\Maps has it, it is a compiled map.
        if (Recover::Bare(text))
        {
            const auto root = Text(Root());
            file = Workflow::Authoring::Utf8Path(Recover::MapFile(text, root, "MapsEd", "path"));
            if (!fs::is_regular_file(file, error))
                if (const auto compiled = Workflow::Authoring::Utf8Path(Recover::MapFile(text, root, "Maps", "path")); fs::is_regular_file(compiled, error))
                    RefuseCompiled(compiled);
        }
        if (!fs::is_regular_file(file, error)) Invalid("There is no map file at " + Text(file) + ".");
        if (Lower(Workflow::Authoring::Utf8Text(file.extension())) != ".sdc") Invalid("The editor opens .sdc map files: " + Text(file.filename()));
        RefuseCompiled(file);
        RefuseUnsaved(q, "open another map");
        const auto engine = EnginePath(file);
        std::vector<std::string> warnings;
        {
            Collecting damage;
            EditorExtras::OpenMap(engine, false);
            warnings = damage.lines;
        }
        // The Save target in full, as File > Open leaves it.
        if (engine != Workflow::Authoring::Utf8Text(file)) Editor::SetMapFile(file.string());
        auto state = State();
        if (!warnings.empty()) state["warnings"] = warnings;
        return state;
    }

    Json SaveMap(const Json& q)
    {
        const auto current = Editor::MapFile();
        fs::path target;
        if (q.contains("path") && !q.at("path").is_null()) target = MapPath(q.at("path").get<std::string>());
        else if (current.empty()) Invalid("The map has no file yet: give map.save a path, such as \"NEWD.sdc\" (saved in Packages\\MapsEd).");
        else target = Workflow::Authoring::Utf8Path(current);
        std::error_code error;
        target = fs::weakly_canonical(target, error);
        if (error) target = target.lexically_normal();
        CheckSaveTarget(target);
        const bool sameFile = !current.empty() && UnsavedChanges::SameFile(Workflow::Authoring::Utf8Text(target), current);
        if (!sameFile && fs::exists(target, error) && !q.value("overwrite", false))
            Refuse(Text(target) + " is another map's file. Pass \"overwrite\": true to save over it (the file it replaces is kept in System\\ReloadedEditor\\Backups).", "exists");
        // The playable copy every save writes must not replace a compiled
        // original, which nothing backs up or could make again; overwrite
        // does not reach it.
        if (const auto outputs = Recover::OutputsFor(Text(Root()), Text(target.stem())); Recover::ReplacesCompiledOriginal(outputs, ExistsText))
            Refuse("Saving as " + Text(target.filename()) + " would replace " + outputs.playable +
                       ", a compiled map with no editable map of that name in Packages\\MapsEd (such as a downloaded map, or the one a recovery came from): every save also "
                       "writes its playable copy to Packages\\Maps, and that original could not be made again. Choose another name.",
                   "compiled_original", {{"playable", outputs.playable}});
        RebuildAllMaps::SaveMapTo(EnginePath(target));
        if (!sameFile) Editor::SetMapFile(target.string());
        SyncLibrary();
        Json result{{"file", Text(target)}, {"saved", true}};
        if (!sameFile) result["previous"] = current.empty() ? Json() : Json(Utf8(current));
        return result;
    }

    Json BuildAll(const Json&)
    {
        const auto started = std::chrono::steady_clock::now();
        auto log = RebuildAllMaps::BuildCurrentMap();
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
        Json lines = Json::array();
        for (auto& line : log) lines.push_back(Utf8(line));
        return {{"ok", true}, {"log", lines}, {"seconds", std::round(seconds * 10) / 10}};
    }

    // ------------------------------------------------ compiled map recovery --

    // map.recover is File > Recover Compiled Map without its dialogs: a
    // compiled map becomes a new editable map in Packages\MapsEd, rebuilt,
    // lit, saved, reopened and checked, and the reply is its Recovery Report.
    // What would stop it is checked first, and that is all a dry run does:
    // the two files, a name no file of the recovery uses yet, unsaved changes
    // (recovery starts with MAP NEW), a recovery or Rebuild All Maps already
    // running, and the packages the map imports, as loading it without one
    // opens a dialog that waits for the user.
    struct RecoverPlan
    {
        Recover::Options options;
        fs::path source, destination;
        Recover::Outputs outputs;
        Recover::Checked checked;
    };

    // The lowercase names of the installed packages: the files of a package
    // kind in each Packages folder and in System, as the engine finds them.
    std::set<std::string> InstalledPackages()
    {
        std::vector<fs::path> folders{Editor::Directory().parent_path()};
        std::error_code error;
        for (fs::directory_iterator it(Root() / "Packages", error), end; !error && it != end; it.increment(error))
        {
            std::error_code item;
            if (it->is_directory(item)) folders.push_back(it->path());
        }
        std::set<std::string> names;
        for (const auto& folder : folders)
        {
            std::error_code walk;
            for (fs::directory_iterator it(folder, walk), end; !walk && it != end; it.increment(walk))
            {
                std::error_code item;
                if (!it->is_regular_file(item)) continue;
                const auto file = Text(it->path().filename());
                if (Recover::PackageFile(Recover::Extension(file))) names.insert(Recover::Lower(Recover::Stem(file)));
            }
        }
        return names;
    }
    // Recovery hands its paths to the engine in the ANSI code page.
    bool AnsiPath(const fs::path& path)
    {
        try { return fs::path(path.string()) == path; }
        catch (const std::exception&) { return false; }
    }

    RecoverPlan PlanRecovery(const Json& q)
    {
        RecoverPlan plan;
        plan.options = Recover::ReadOptions(q, MapRecovery::MergeGeometryEnabled(), MapRecovery::RecoverLightsEnabled());
        const auto& o = plan.options;
        auto& checks = plan.checked.checks;
        if (MapRecovery::Running())
            throw Bridge::Error(Bridge::Code::Busy, "A map recovery is already running in the editor (File > Recover Compiled Map); try again once it has finished.", "recovery");
        if (RebuildAllMaps::Running()) throw Bridge::Error(Bridge::Code::Busy, "Rebuild All Maps is running; recover the map once it has finished.", "rebuild");
        const auto root = Text(Root());

        // The compiled map.
        const auto named = Recover::MapFile(o.source, root, "Maps", "source");
        plan.source = Workflow::Authoring::Utf8Path(named);
        std::error_code error;
        if (!fs::is_regular_file(plan.source, error))
            Invalid("There is no compiled map at " + named + ". Name one in Packages\\Maps, such as \"OffsD\", or give its full path.");
        if (Recover::Lower(Recover::Extension(named)) != ".sdc") Invalid("A compiled map is a .sdc file, not " + Recover::Leaf(named) + ".");
        if (const auto canonical = fs::weakly_canonical(plan.source, error); !error) plan.source = canonical;
        const auto source = Text(plan.source);
        std::error_code same;
        const bool inMapsEd = Recover::SourceMapPath(source, root) || fs::equivalent(plan.source.parent_path(), MapsEd(), same);
        // Nothing in the file says which it is, so the folder decides unless
        // the request says it is a legacy recovered map or a compiled copy.
        if (inMapsEd && !o.legacy)
            Refuse(source + " is in Packages\\MapsEd, where editable source maps live: if it is one, open it with map.open (map_file action \"open\"). "
                       "If it is a legacy recovered map (saved in compiled layout by an older RE+) or a compiled map copied there, recover it with \"legacy\": true, "
                       "as File > Convert Legacy Recovered Map does.",
                   "source_map", {{"source", source}});
        const auto stem = Text(plan.source.stem());
        if (inMapsEd) checks.push_back("source is in Packages\\MapsEd; recovered as a legacy recovered map or compiled copy (File > Convert Legacy Recovered Map)");
        else if (Recover::CompiledMapPath(source, root))
        {
            checks.push_back("source is a compiled map in Packages\\Maps");
            if (Exists(MapsEd() / plan.source.filename()))
                checks.push_back("Packages\\MapsEd\\" + Text(plan.source.filename()) + " exists: it is normally this map's editable source, which map.open opens as it is");
        }
        else checks.push_back("source is outside Packages\\Maps; it must be a compiled map");

        // The new map, and every file its recovery writes.
        auto destination = Workflow::Authoring::Utf8Path(Recover::MapFile(o.destination, root, "MapsEd", "destination"));
        if (const auto canonical = fs::weakly_canonical(destination, error); !error) destination = canonical;
        else destination = destination.lexically_normal();
        CheckSaveTarget(destination);
        plan.destination = MapsEd() / destination.filename();
        const auto destinationStem = Text(plan.destination.stem());
        if (!MapRecoveryModel::AssetFileFits(destinationStem))
            Invalid("The new map's name " + destinationStem + " (map.recover's destination, map_recover's name) is too long: the editor saves the assets a compiled map carries as "
                    "Packages\\StaticMeshes\\" + MapRecoveryModel::AssetPackageName(destinationStem) +
                    ".usx, and cannot save a file with that long a name. Use at most 42 characters, 33 when the name starts with a digit.");
        plan.outputs = Recover::OutputsFor(root, destinationStem);
        if (const auto found = TakenOutputs(destinationStem); !found.empty())
        {
            const auto spare = FreeDestination(stem);
            Json details{{"existing", found}};
            if (!spare.empty()) details["suggestion"] = spare;
            Refuse("The new map's name " + destinationStem + " (map.recover's destination, map_recover's name) is taken: " + found.front().get<std::string>() +
                       (found.size() > 1 ? " and " + std::to_string(found.size() - 1) + " more" : std::string()) + " already exist" + (found.size() > 1 ? "" : "s") +
                       ", and recovery never replaces a file. Choose another name" + (spare.empty() ? std::string(".") : ", such as \"" + spare + "\"."),
                   "destination_exists", details);
        }
        checks.push_back("destination " + destinationStem + ".sdc and its Maps copy, recovery folder and asset package are all free");
        // The source is only copied, through wide calls, into the recovery
        // folder: the engine is handed that copy and the outputs.
        const auto folder = Workflow::Authoring::Utf8Path(plan.outputs.folder);
        if (!AnsiPath(plan.destination) || !AnsiPath(folder))
            Invalid("The editor cannot recover into these paths: it hands them to its console in the system's code page, which cannot spell " +
                    Text(AnsiPath(plan.destination) ? folder : plan.destination.parent_path()) + ".");

        // Unsaved work: recovery starts with a new map, which would lose it.
        RefuseUnsaved(q, "recover a map (recovery starts with a new map)");
        checks.push_back(Unsaved() ? "the open map's unsaved changes will be discarded" : "the open map has no unsaved changes");

        // The packages the map imports: each must be installed.
        std::vector<std::string> imports;
        try { imports = MapPackage::Imports(plan.source); }
        catch (const std::exception& e) { Invalid(Text(plan.source.filename()) + " is not a map package the editor can read: " + Utf8(e.what())); }
        const auto missing = Recover::Missing(imports, InstalledPackages(), stem, MapPackage::RuntimePackage);
        if (!missing.empty())
        {
            std::string list;
            for (const auto& name : missing) list += (list.empty() ? "" : ", ") + name;
            Refuse(Text(plan.source.filename()) + " imports " + std::to_string(missing.size()) + (missing.size() > 1 ? " packages" : " package") +
                       " that no file in Packages or System provides: " + list + ". Loading the map would stop at a dialog asking for " + (missing.size() > 1 ? "them" : "it") +
                       ". Install " + (missing.size() > 1 ? "them" : "it") + " (textures in Packages\\Textures, static meshes in Packages\\StaticMeshes, sounds in Packages\\Sounds, scripts in System), then try again.",
                   "missing_packages", {{"missing", missing}});
        }
        checks.push_back(std::to_string(imports.size()) + " packages the map imports directly, each installed or supplied by the game (the packages those import are not checked)");
        checks.push_back(o.merge ? "geometry merging on (File > Merge Recovered Geometry)" : "geometry merging off: only cells sharing whole faces are joined");
        checks.push_back(o.recoverLights ? "the lights the cook stripped are brought back ([MapRecovery] RecoverLights)"
                                         : "the lights the cook stripped are not brought back: a relight comes out darker than the original");
        checks.push_back(o.keepXboxOnly ? "Xbox-only actors are kept as common content" : "Xbox-only actors are left out (keepXboxOnly keeps them)");

        plan.checked.source = source;
        plan.checked.destination = Text(plan.destination);
        plan.checked.merge = o.merge;
        plan.checked.recoverLights = o.recoverLights;
        plan.checked.keepXboxOnly = o.keepXboxOnly;
        plan.checked.imports = imports.size();
        plan.checked.sourceBytes = fs::file_size(plan.source, error);
        return plan;
    }

    Json RecoverMap(const Json& q)
    {
        const auto plan = PlanRecovery(q);
        if (Current().dryRun || (q.contains("dryRun") && q.at("dryRun").is_boolean() && q.at("dryRun").get<bool>())) return Recover::DryRun(plan.checked);
        const auto& o = plan.options;
        MapRecovery::RecoveryOptions options;
        options.mergeGeometry = o.merge;
        options.recoverLights = o.recoverLights;
        options.keepXboxOnly = o.keepXboxOnly;
        const HWND owner = Editor::MainWindow();
        Recover::Throttle throttle;
        auto reached = MapRecoveryModel::Stage::Preparing;
        MapRecovery::RecoveryOutcome outcome;
        std::string error;
        bool success = false;
        std::vector<std::string> warnings;
        const auto started = std::chrono::steady_clock::now();
        {
            // The menu command's progress window, whose Cancel works too, and
            // the frame disabled meanwhile as the menu command keeps it: clicks
            // queued on it would otherwise all play out when recovery returns.
            MapRecoveryUi::Progress window(owner);
            options.progress = [&](MapRecoveryModel::Stage stage, double fraction)
            {
                reached = stage;
                const auto fields = throttle.Next(stage, fraction);
                if (!fields.is_null()) McpBridge::OpProgress("recovering", fields);
                const bool going = window.Update(stage, fraction);
                // A question the bridge does not know was answered with its
                // most cautious button: recovery stops while it still may.
                return going && !McpBridge::OpCancelRequested() && !McpBridge::DialogBlocked();
            };
            struct Disabled
            {
                HWND frame;
                bool was;
                explicit Disabled(HWND handle) : frame(handle), was(handle && IsWindowEnabled(handle)) { if (was) EnableWindow(frame, FALSE); }
                ~Disabled() { if (was) EnableWindow(frame, TRUE); }
                Disabled(const Disabled&) = delete;
                Disabled& operator=(const Disabled&) = delete;
            } disabled(owner);
            Collecting damage;
            const HCURSOR cursor = SetCursor(LoadCursor(nullptr, IDC_WAIT));
            success = MapRecovery::RecoverToSource(plan.source, plan.destination, error, options, &outcome);
            SetCursor(cursor);
            warnings = damage.lines;
        }
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
        const Json at{{"stage", MapRecoveryModel::Info(reached).name}, {"stageIndex", static_cast<int>(reached)}, {"seconds", std::round(seconds * 10) / 10}};
        if (outcome.cancelled)
        {
            if (owner) SetWindowTextA(owner, RE_PLUS_WINDOW_TITLE);
            throw Bridge::Error(Bridge::Code::Cancelled, Utf8(error), "cancelled", at);
        }
        if (!success)
        {
            // Whatever is left open was never saved; the title says so too.
            if (owner) SetWindowTextA(owner, RE_PLUS_WINDOW_TITLE " - [Recovery failed - not saved]");
            MapRecovery::ArmViewportExceptionDiagnostic();
            // What it left for inspection, which also keeps the name taken.
            auto details = at;
            Json left = Json::array();
            for (const auto& path : Recover::MustBeFree(plan.outputs))
                if (ExistsText(path)) left.push_back(path);
            details["left"] = left;
            if (!outcome.folder.empty() && Exists(outcome.folder)) details["folder"] = Text(outcome.folder);
            throw Bridge::Error(Bridge::Code::EditorError, Utf8(error), "recovery_failed", details);
        }
        if (owner) SetWindowTextA(owner, (RE_PLUS_WINDOW_TITLE " - [" + plan.destination.stem().string() + "]").c_str());
        Recover::Finished done;
        done.file = Text(plan.destination);
        done.source = plan.checked.source;
        done.report = Text(outcome.details);
        done.folder = Text(outcome.folder);
        done.merge = o.merge;
        done.recoverLights = o.recoverLights;
        done.keepXboxOnly = o.keepXboxOnly;
        done.seconds = seconds;
        auto result = Recover::Result(done, outcome.counts, outcome.rows, o.maxRows);
        result["playable"] = plan.outputs.playable;
        // Assets the compiled map carried inside it now live in their own
        // package, which goes with the playable map.
        if (Exists(Workflow::Authoring::Utf8Path(plan.outputs.assets)))
        {
            result["assetPackage"] = plan.outputs.assets;
            result["note"] = "Ship " + Recover::Leaf(plan.outputs.assets) + " (Packages\\StaticMeshes) with the playable map.";
        }
        if (!warnings.empty()) result["warnings"] = warnings;
        return result;
    }

    // ---------------------------------------------------------- pictures --

    // A camera given in a request, {location, rotation}: the viewport's
    // camera moves there, and the view returned puts it back afterwards
    // (Editor::RestoreView), as Working Views restore it.
    Json PlaceCamera(const LevelSnapshot::Perspective& viewport, const Json& camera, const std::string& kind)
    {
        if (!camera.is_object()) Invalid("camera is {location: [x, y, z], rotation: [pitch, yaw, roll]}.");
        auto view = Editor::CaptureView();
        Json entry;
        for (const auto& c : view.at("cameras")) if (c.value("slot", -1) == viewport.slot) entry = c;
        if (entry.is_null()) throw std::runtime_error("The " + kind + " viewport's camera could not be read.");
        auto moved = entry;
        if (camera.contains("location"))
        {
            const auto at = camera.at("location").get<Workflow::Vector>();
            for (double v : at) if (!std::isfinite(v) || std::abs(v) > 1000000) Invalid("camera.location is [x, y, z] inside the world.");
            moved["position"] = at;
        }
        if (camera.contains("rotation")) moved["rotation"] = camera.at("rotation").get<Workflow::Rotation>();
        Editor::RestoreView({{"cameras", Json::array({moved})}, {"actors", Json::array()}});
        return {{"cameras", Json::array({entry})}, {"actors", Json::array()}};
    }

    Json Screenshot(const Json& q)
    {
        const auto kind = q.value("viewport", std::string("perspective"));
        const int maxEdge = q.value("maxEdge", 1024);
        if (maxEdge < 16 || maxEdge > 2048) Invalid("maxEdge is 16 to 2048 pixels.");
        if (const HWND frame = Editor::MainWindow(); frame && IsIconic(frame)) Refuse("The editor is minimised; a screenshot needs its window restored.", "minimised");
        const auto viewport = LevelSnapshot::FindViewport(kind);

        // A camera given in the request: the viewport's camera moves there for
        // the shot and goes back afterwards.
        Json restore;
        if (q.contains("camera") && !q.at("camera").is_null()) restore = PlaceCamera(viewport, q.at("camera"), kind);
        Editor::CameraState framed;
        auto putBack = [&]
        {
            try { Editor::RestoreCamera(framed); } catch (const std::exception&) {}
            if (!restore.is_null()) try { Editor::RestoreView(restore); } catch (const std::exception&) {}
        };
        LevelSnapshot::Picture picture;
        // The camera the picture was taken from, so the caller can draw world
        // points onto it (view_screenshot's overlay); left out if unreadable.
        Json camera;
        try
        {
            if (q.contains("frame") && q.at("frame").is_array() && !q.at("frame").empty())
            {
                RECT r{};
                GetClientRect(viewport.window, &r);
                framed = Editor::FrameCamera(viewport.camera, q.at("frame"), r.bottom > 0 ? static_cast<double>(r.right) / r.bottom : 4.0 / 3);
            }
            picture = LevelSnapshot::ViewportImage(viewport, maxEdge);
            try { camera = Editor::ViewportCamera(viewport.camera); }
            catch (const std::exception& e) { Logger::log(std::string("MCP: the screenshot's camera could not be read: ") + e.what()); }
        }
        catch (...) { putBack(); throw; }
        putBack();
        Json result{{"png", Bridge::Base64(picture.png)}, {"mimeType", "image/png"}, {"width", picture.width}, {"height", picture.height}, {"viewport", kind}};
        if (!camera.is_null()) result["camera"] = camera;
        return result;
    }

    // ge.scan: every geometric event of the open map, stock or placed by
    // hand, which the editor keeps no list of that RE+ can read: a MAP EXPORT
    // into a file beside the blobs, read a line at a time for its GE blocks
    // (McpGeScanModel.h), then deleted. The export is the cost, so the result
    // says how long it took.
    Json ScanGeometricEvents(const Json& q)
    {
        GeScan::Scanner scanner(GeScan::ReadFilter(q));
        const auto folder = McpBridge::Directory();
        std::error_code error;
        fs::create_directories(folder, error);
        const auto file = folder / ("ge-scan-" + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(GetTickCount64()) + ".t3d");
        struct Remove
        {
            fs::path file;
            ~Remove() { std::error_code ignored; fs::remove(file, ignored); }
        } remove{file};
        const auto started = std::chrono::steady_clock::now();
        std::string failure;
        if (!MapRecovery::ExportMapFile(file, failure)) throw std::runtime_error(failure.empty() ? std::string("The editor could not export the map.") : failure);
        const auto exported = std::chrono::steady_clock::now();
        std::ifstream in(file, std::ios::binary);
        if (!in) throw std::runtime_error("The editor did not write its map export (" + Text(file) + ").");
        uint64_t bytes = 0;
        for (std::string line; std::getline(in, line);)
        {
            bytes += line.size() + 1;
            scanner.Line(line);
        }
        if (in.bad()) throw std::runtime_error("The map export could not be read (" + Text(file) + ").");
        const auto scanned = std::chrono::steady_clock::now();
        auto ms = [](std::chrono::steady_clock::time_point from, std::chrono::steady_clock::time_point to)
        {
            return static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(to - from).count());
        };
        auto result = scanner.Result();
        result["timing"] = {{"exportMs", ms(started, exported)}, {"scanMs", ms(exported, scanned)}, {"exportBytes", bytes}};
        return result;
    }

    // ---------------------------------------------------------- analyses --

    // renderbudget.scan {zone, camera, top}: camera true also measures what
    // the perspective viewport's camera draws where it stands; {location,
    // rotation} puts that camera there for the measure and back afterwards.
    Json RenderBudgetScan(const Json& q)
    {
        const auto camera = q.contains("camera") ? q.at("camera") : Json();
        if (camera.is_null() || camera == false) return RenderBudget::Scan(q, false);
        if (camera == true) return RenderBudget::Scan(q, true);
        const auto viewport = LevelSnapshot::FindPerspective();
        const auto restore = PlaceCamera(viewport, camera, "perspective");
        Json result;
        try { result = RenderBudget::Scan(q, true); }
        catch (...)
        {
            try { Editor::RestoreView(restore); } catch (const std::exception&) {}
            throw;
        }
        try { Editor::RestoreView(restore); } catch (const std::exception& e) { result["warning"] = std::string("The camera was not put back: ") + e.what(); }
        return result;
    }

    // ------------------------------------------------- packages and assets --

    Json ImportTexture(const Json& q)
    {
        const auto stem = NamedMap("a texture package");
        const auto package = q.at("package").get<std::string>();
        CheckPackage(package, stem, kTextures);
        const auto fileText = q.at("file").get<std::string>();
        const auto file = Workflow::Authoring::Utf8Path(fileText);
        if (file.is_relative()) Invalid("Give the image's full path: " + fileText);
        if (!Bridge::EngineSafePath(fileText)) Invalid("The editor's importer reads plain ASCII paths without quotes: copy the image to such a path first (" + fileText + ").");
        Json op{{"op", "texture"}, {"package", package}, {"name", q.at("name")}, {"file", fileText}};
        for (const char* key : {"group", "format", "mips", "masked", "alphaTexture", "lodSet"})
            if (q.contains(key) && !q.at(key).is_null()) op[key] = q.at(key);
        Json operations = Json::array();
        // A package with a file that is not in memory is read first, so the
        // save after the import keeps what the file holds.
        std::error_code error;
        const auto existing = Root() / "Packages" / "Textures" / (package + ".utx");
        const bool load = fs::exists(existing, error) && !PackageLoaded(package);
        if (load) operations.push_back({{"op", "load"}, {"package", package}});
        operations.push_back(op);
        const Json document{{"format", "scct.map-changes"}, {"version", 2}, {"map", "*"}, {"description", "MCP asset.texture"}, {"operations", operations}};
        const auto applied = Editor::ApplyMapAuthoring(document);
        return {{"texture", Workflow::Authoring::TexturePath(op)}, {"package", package}, {"loaded", load}, {"done", applied.value("assets", Json::array())},
                {"note", "Imported in memory: save the package with package.save to keep it."}};
    }

    Json SavePackage(const Json& q)
    {
        const auto stem = NamedMap("a package");
        const auto package = q.at("package").get<std::string>();
        Token(package, "A package name");
        const auto& kind = SaveKind(package);
        CheckPackage(package, stem, kind);
        const auto folder = Root() / "Packages" / kind.folder;
        const auto file = folder / (package + kind.extension);
        std::error_code error;
        fs::create_directories(folder, error);
        Json result{{"package", package}, {"file", Text(file)}, {"kind", &kind == &kMeshes ? "staticmesh" : "texture"}};
        if (!PackageLoaded(package, kind.assets))
            Refuse(package + " is not in memory, so there is nothing to save. Import into it with asset.texture or asset.mesh first.", "not_loaded");
        if (fs::exists(file, error))
        {
            if (!q.value("overwrite", false)) Refuse(Text(file) + " exists. Pass \"overwrite\": true to replace it (the old file is backed up first).", "exists");
            const auto backups = Editor::Directory() / "map-json-backups";
            fs::create_directories(backups, error);
            const auto backup = backups / (package + "." + std::to_string(std::chrono::system_clock::now().time_since_epoch().count()) + kind.extension);
            if (!fs::copy_file(file, backup, fs::copy_options::overwrite_existing, error)) throw std::runtime_error("Cannot back up " + Text(file) + "; it was not replaced.");
            result["backup"] = Text(backup);
        }
        const auto started = fs::file_time_type::clock::now() - std::chrono::seconds(2);
        if (!Editor::Exec("OBJ SAVEPACKAGE PACKAGE=\"" + package + "\" FILE=\"" + EnginePath(file) + "\"") || !fs::exists(file, error) || fs::last_write_time(file, error) < started)
            throw std::runtime_error("The editor did not save " + package + " to " + Text(file) + ".");
        result["size"] = fs::file_size(file, error);
        return result;
    }

    // What an ASCII Scene Export holds: the objects drawn, and the MCD ones
    // (MCDCX_ convex hulls and the like) the importer makes the mesh's
    // collision of instead. Without any, every triangle collides.
    struct AseObjects { size_t visible = 0, collision = 0; };
    AseObjects ReadAse(const fs::path& file)
    {
        std::error_code error;
        const auto size = fs::file_size(file, error);
        if (error) Invalid("Cannot read " + Text(file) + ".");
        if (size > 256u * 1024 * 1024) Invalid(Text(file.filename()) + " is over 256 MiB; split the model before importing it.");
        std::ifstream in(file, std::ios::binary);
        if (!in) Invalid("Cannot read " + Text(file) + ".");
        AseObjects objects;
        bool header = false, pending = false;
        size_t lines = 0;
        for (std::string line; std::getline(in, line); ++lines)
        {
            if (!header)
            {
                if (line.find("*3DSMAX_ASCIIEXPORT") != std::string::npos) header = true;
                else if (lines > 8) break;
                continue;
            }
            if (line.find("*GEOMOBJECT") != std::string::npos) { pending = true; continue; }
            if (!pending) continue;
            const auto at = line.find("*NODE_NAME");
            if (at == std::string::npos) continue;
            const auto open = line.find('"', at), close = open == std::string::npos ? open : line.find('"', open + 1);
            const auto name = close == std::string::npos ? std::string() : line.substr(open + 1, close - open - 1);
            ++(Lower(name).rfind("mcd", 0) == 0 ? objects.collision : objects.visible);
            pending = false;
        }
        if (!header) Invalid(Text(file.filename()) + " is not an ASCII Scene Export (no *3DSMAX_ASCIIEXPORT header). Export the model as ASE, or give assets_import an .obj to convert.");
        return objects;
    }

    // The Static Mesh Browser's Import, through the console command the
    // browser and RE+'s conveyor belts use. A mesh is never replaced: actors
    // that use it would change shape with no Undo.
    Json ImportMesh(const Json& q)
    {
        for (const char* key : {"file", "package", "name"})
            if (!q.contains(key) || !q.at(key).is_string())
                Invalid(std::string("asset.mesh takes file (the .ase's full path), package (<Map>_STM) and name; ") + key + " is missing or not text.");
        if (q.contains("group") && !q.at("group").is_null() && !q.at("group").is_string()) Invalid("asset.mesh: group is text.");
        const auto stem = NamedMap("a static mesh package");
        const auto package = q.at("package").get<std::string>();
        const auto name = q.at("name").get<std::string>();
        const auto group = q.contains("group") && !q.at("group").is_null() ? q.at("group").get<std::string>() : std::string();
        Token(package, "A package name");
        Token(name, "A static mesh name");
        if (!group.empty()) Token(group, "A group name");
        CheckPackage(package, stem, kMeshes);
        const auto fileText = q.at("file").get<std::string>();
        const auto file = Workflow::Authoring::Utf8Path(fileText);
        if (file.is_relative()) Invalid("Give the .ase file's full path: " + fileText);
        if (!Bridge::EngineSafePath(fileText)) Invalid("The editor's importer reads plain ASCII paths without quotes: copy the file to such a path first (" + fileText + ").");
        if (Lower(Workflow::Authoring::Utf8Text(file.extension())) != ".ase")
            Invalid("The editor imports static meshes from ASCII Scene Export (.ase) files, not " + Text(file.filename()) + "; assets_import converts .obj models.");
        std::error_code error;
        if (!fs::is_regular_file(file, error)) Invalid("There is no file at " + fileText + ".");
        const auto objects = ReadAse(file);
        if (!objects.visible)
            Invalid(Text(file.filename()) + " has no geometry to draw" + (objects.collision ? " (only MCD collision objects)." : "."));

        // collision: true (or "hulls") needs the file's own collision
        // objects; false (or "triangles") accepts per-triangle collision.
        std::string collision = "auto";
        if (q.contains("collision") && !q.at("collision").is_null())
        {
            const auto& c = q.at("collision");
            if (c.is_boolean()) collision = c.get<bool>() ? "hulls" : "triangles";
            else if (c.is_string() && (c == "auto" || c == "hulls" || c == "triangles")) collision = c.get<std::string>();
            else Invalid("collision is \"auto\", \"hulls\" (the file must carry MCDCX_ collision objects) or \"triangles\" (every triangle collides).");
        }
        Json warnings = Json::array();
        if (!objects.collision)
        {
            const std::string why = Text(file.filename()) + " has no MCDCX_ collision objects, so every triangle of " + name +
                                    " collides, which the wiki (static-meshes) says is worse for performance. Add convex hulls named MCDCX_" + name + "_1, MCDCX_" + name +
                                    "_2 ... in the modelling tool";
            if (collision == "hulls") Invalid(why + ", then import again.");
            if (collision == "auto") warnings.push_back(why + ", or pass collision \"triangles\" to accept it.");
        }

        const bool load = LoadMeshPackage(package);
        const auto path = package + (group.empty() ? std::string() : "." + group) + "." + name;
        for (const char* kind : {kMeshes.assets, kTextures.assets, "sound"})
            if (!AssetAt(path, kind).is_null())
                Refuse(path + " already exists. Import under a new name: asset.mesh never replaces an asset, as the actors using it would change with no Undo.", "exists", {{"path", path}});

        std::string command = "STATICMESH IMPORT FILE=\"" + fileText + "\" NAME=\"" + name + "\" PACKAGE=\"" + package + "\"";
        if (!group.empty()) command += " GROUP=\"" + group + "\"";
        std::string output;
        const bool accepted = Editor::Exec(command, output);
        const auto mesh = AssetAt(path, kMeshes.assets);
        if (mesh.is_null())
        {
            auto said = output.substr(0, std::min<size_t>(output.size(), 600));
            while (!said.empty() && (said.back() == '\r' || said.back() == '\n' || said.back() == ' ')) said.pop_back();
            throw std::runtime_error("The editor's static mesh importer did not create " + path + " from " + fileText + (accepted ? "" : " (it refused the command)") +
                                     (said.empty() ? std::string(".") : ": " + said));
        }
        return {{"mesh", path}, {"package", package}, {"bounds", mesh.value("bounds", Json())}, {"loaded", load},
                {"collision", {{"objects", objects.collision}, {"mode", objects.collision ? "hulls" : "triangles"}}}, {"objects", objects.visible}, {"warnings", warnings},
                {"note", "Imported in memory: save the package with package.save to keep it (Packages\\StaticMeshes\\" + package + ".usx)."}};
    }

    // What Map Design keeps of the open map in the workflow library: its
    // pieces (design.block / design.blockbatch records) and elements.
    Json DesignPieces(const Json&)
    {
        const auto entry = WorkflowTools::LibraryEntry();
        const auto design = entry.is_object() && entry.contains("design") && entry.at("design").is_object() ? entry.at("design") : Json::object();
        auto list = [&](const char* key) { return design.contains(key) && design.at(key).is_array() ? design.at(key) : Json::array(); };
        Json result{{"pieces", list("pieces")}, {"elements", list("elements")}, {"map", Editor::AuthoringMap()}};
        result["count"] = result["pieces"].size();
        return result;
    }

    Json InterfaceTexture(const Json& q)
    {
        NamedMap("the interface package");
        const auto file = Workflow::Authoring::Utf8Path(q.at("file").get<std::string>());
        return LevelSnapshot::ApplyInterfaceTexture(q.at("slot").get<std::string>(), file);
    }

    Json BuildUas(const Json& q)
    {
        const auto stem = NamedMap("the .uas");
        // Interface and the map's ambient package go in every map's .uas.
        std::vector<std::string> packages{"Interface", "Amb_" + stem};
        if (q.contains("packages"))
            for (const auto& package : q.at("packages"))
            {
                const auto name = package.get<std::string>();
                if (std::none_of(packages.begin(), packages.end(), [&](const std::string& p) { return Same(p, name); })) packages.push_back(name);
            }
        const double quality = q.value("quality", 5.0);
        if (!std::isfinite(quality) || quality < 0 || quality > 10) Invalid("quality is an OGG quality from 0 to 10 (5 is the shipped default).");
        return SoundBrowser::BuildUas(stem, packages, static_cast<float>(quality));
    }

    // --------------------------------------- older ops a bridge call reaches --

    // authoring.apply / authoring.preview, as WorkflowTools' chain runs them
    // (McpOps answers first). Over the pipe a document's texture and save
    // operations write only the map's own packages: its save replaces
    // Packages\Textures\<package>.utx, a stock package's included. A load
    // only reads, so it stays allowed. The preview refuses what the apply
    // would, so a dry run or the approval window says so first.
    Json Authoring(const Json& q, bool apply)
    {
        auto document = q.at("document");
        Workflow::Authoring::Rebase(document, Workflow::Authoring::Utf8Path(q.value("baseDirectory", std::string{})));
        if (Current().call)
            if (const auto refusal = Safety::DocumentRefusal(document, MapStem(), ExistingPackageFile))
                throw Bridge::Error(refusal.code, Utf8(refusal.message), refusal.reason);
        return apply ? Editor::ApplyMapAuthoring(document) : Editor::PreviewMapAuthoring(document);
    }

    // objimport.import over the pipe: the mesh and its .mtl's textures go
    // only into MyLevel or the map's own <Map>_<name> package, as asset.mesh's
    // do (Safety::ObjImportRefusal). File > Import OBJ Mesh still takes any.
    // A <Map>_STM with a file is read first, as asset.mesh does, so the save
    // after the import keeps what the file held.
    Json ImportObj(const Json& q)
    {
        if (Current().call)
            if (const auto refusal = Safety::ObjImportRefusal(q, MapStem(), ExistingPackageFile)) throw Bridge::Error(refusal.code, refusal.message, refusal.reason);
        const auto package = q.contains("package") && q.at("package").is_string() ? q.at("package").get<std::string>() : std::string("MyLevel");
        const bool load = Lower(package) != "mylevel" && Safety::Token(package) && LoadMeshPackage(package);
        auto result = Editor::ImportObjMesh(q);
        if (result.is_object()) result["loaded"] = load;
        return result;
    }

    // "20261128-142233-123": a folder name of its own for each export.
    std::string Stamp()
    {
        SYSTEMTIME now{};
        GetLocalTime(&now);
        char text[32];
        std::snprintf(text, sizeof(text), "%04u%02u%02u-%02u%02u%02u-%03u", static_cast<unsigned>(now.wYear), static_cast<unsigned>(now.wMonth), static_cast<unsigned>(now.wDay),
                      static_cast<unsigned>(now.wHour), static_cast<unsigned>(now.wMinute), static_cast<unsigned>(now.wSecond), static_cast<unsigned>(now.wMilliseconds));
        return text;
    }
    // mesh.export: one static mesh asset at its own origin, or the selection
    // or the map as File > Export > Map to OBJ writes them (Safety::
    // ReadMeshExport), as .obj, .mtl and PNG textures in out or
    // <work folder>\meshes\<time>. Over the pipe out must be inside the work
    // folder or [Mcp] WriteRoots (Safety::FolderRefusal).
    Json ExportMesh(const Json& q)
    {
        Safety::MeshExport request;
        if (const auto refusal = Safety::ReadMeshExport(q, request)) throw Bridge::Error(refusal.code, refusal.message, refusal.reason);
        fs::path folder;
        if (!request.out.empty())
        {
            folder = Workflow::Authoring::Utf8Path(request.out);
            if (folder.is_relative()) Invalid("mesh.export: out is a folder's full path, not " + request.out + ". Leave it out for the work folder.");
        }
        else
        {
            const auto work = McpBridge::Current().workDir;
            if (work.empty() || work.is_relative()) Invalid("The server has no work folder ([Mcp] WorkDir): give out, a folder inside [Mcp] WriteRoots.");
            folder = work / "meshes" / Stamp();
        }
        std::error_code error;
        auto resolved = fs::weakly_canonical(folder, error);
        if (error) resolved = folder.lexically_normal();
        if (Current().call)
            if (const auto refusal = Safety::FolderRefusal(resolved, McpBridge::WriteRoots(), "mesh.export's out"))
                throw Bridge::Error(refusal.code, refusal.message, refusal.reason);
        Json options{{"folder", Workflow::Authoring::Utf8Text(resolved)}, {"local", request.local}, {"selection", request.selection},
                     {"textures", request.textures}, {"overwrite", request.overwrite}};
        if (!request.mesh.empty()) options["mesh"] = request.mesh;
        auto result = Editor::ExportMeshObj(options);
        // objimport.import (and assets_import) bring the file back at this size.
        result["reimport"] = {{"scale", 100}, {"up", "z"}};
        return result;
    }

    // optimise.release over the pipe: the release copy goes only into
    // <Game>\Releases, the work folder or [Mcp] WriteRoots (with overwrite it
    // deletes and rewrites the map's files there), and its asset package is
    // one of the map's own. Optimise Map Assets' window still takes any folder.
    Json Release(const Json& q)
    {
        if (!Current().call) return Editor::OptimiseRelease(q);
        const auto stem = NamedMap("the release copy");
        auto options = q;
        fs::path folder = Editor::ReleaseFolder(stem);
        const auto given = q.contains("folder") && !q.at("folder").is_null() ? q.at("folder").get<std::string>() : std::string();
        if (!given.empty())
        {
            folder = Workflow::Authoring::Utf8Path(given);
            if (folder.is_relative()) Invalid("Give the release folder's full path, such as " + Text(Editor::ReleaseFolder(stem)) + ": " + given);
        }
        std::error_code error;
        auto resolved = fs::weakly_canonical(folder, error);
        if (error) resolved = folder.lexically_normal();
        auto roots = McpBridge::WriteRoots();
        const auto releases = fs::weakly_canonical(Root() / "Releases", error);
        roots.insert(roots.begin(), error ? (Root() / "Releases").lexically_normal() : releases);
        if (!Safety::InsideAny(resolved, roots))
            Refuse("The release copy is written only in the game's Releases folder, the work folder and [Mcp] WriteRoots (" + Safety::RootList(roots) + "), not " + Text(resolved) +
                       ". Leave folder out for " + Text(Editor::ReleaseFolder(stem)) + ", or ask the user to add the folder to WriteRoots in System\\Reloaded_Editor.ini.",
                   "outside_write_roots");
        if (!given.empty())
        {
            // Optimise Map Assets reads the folder in the ANSI code page, as its window gives it.
            std::string ansi;
            try { ansi = resolved.string(); }
            catch (const std::exception&) { ansi.clear(); }
            if (ansi.empty() || fs::path(ansi) != resolved) Invalid("The editor cannot write to " + Text(resolved) + " by name: choose a folder whose path the system's code page can spell.");
            options["folder"] = ansi;
        }
        else options.erase("folder");
        if (q.value("destination", std::string("map")) != "map") CheckPackage(q.value("assetPackage", std::string()), stem, kMeshes);
        return Editor::OptimiseRelease(options);
    }

    // ------------------------------------------- objects and Map Settings --

    namespace Objects = Mcp::Objects;
    // An object is named by its full path, Package.Group.Name: the editor
    // finds it by the whole path, so the first part is its package.
    std::string ObjectPath(const Json& q, const char* op)
    {
        if (!q.contains("path") || !q.at("path").is_string() || q.at("path").get<std::string>().empty())
            Invalid(std::string(op) + " takes path, an object's full name: Package.Group.Name, as assets.search lists it.");
        return q.at("path").get<std::string>();
    }
    void RequireLoaded(const std::string& path)
    {
        if (Editor::ObjectFacts(path).is_null())
            Invalid("No loaded object " + path + ". Name it in full (Package.Group.Name, as assets.search lists it) and load its package first.");
    }
    Json Before(const Json& q)
    {
        if (!q.contains("before") || q.at("before").is_null()) return Json();
        if (!q.at("before").is_object()) Invalid("before is the values object.inspect or mapsettings.get returned, all of them or only those being changed.");
        return q.at("before");
    }

    Json InspectObject(const Json& q)
    {
        const auto path = ObjectPath(q, "object.inspect");
        RequireLoaded(path);
        auto result = Editor::InspectObject(path);
        const auto stem = MapStem();
        const auto refusal = Objects::ObjectRefusal(path, stem);
        result["writable"] = !refusal;
        if (refusal) result["reason"] = refusal.reason.empty() ? refusal.code : refusal.reason;
        else result["save"] = Objects::SaveHint(Objects::Package(path), stem);
        return result;
    }
    // object.set and mapsettings.set: the change checked against the object
    // as it is now and against before (the values the caller read), then
    // written in one step. A dry run stops after the checks.
    Json SetProperties(const char* op, const std::string& path, const Json& properties, const Json& before, const std::string& save)
    {
        const auto snapshot = Editor::InspectObject(path);
        if (const auto key = Objects::Changed(snapshot.at("values"), before); !key.empty())
            throw Bridge::Error(Bridge::Code::Stale, path + " changed since it was read (" + key + "). Read it again.");
        const auto prepared = Objects::Prepare(snapshot, properties, path);
        if (Current().dryRun) return Objects::Outcome(op, path, prepared, snapshot.at("values"), true, save);
        // before was checked above, names in any case, on this same thread:
        // the native write need not check it again with exact names.
        const auto fresh = Editor::SetObjectProperties(path, prepared.changes, Json());
        return Objects::Outcome(op, path, prepared, fresh.at("values"), false, save);
    }
    Json SetObject(const Json& q)
    {
        const auto path = ObjectPath(q, "object.set");
        const auto stem = MapStem();
        if (const auto refusal = Objects::ObjectRefusal(path, stem)) throw Bridge::Error(refusal.code, refusal.message, refusal.reason);
        RequireLoaded(path);
        return SetProperties("object.set", path, q.contains("properties") ? q.at("properties") : Json(), Before(q), Objects::SaveHint(Objects::Package(path), stem));
    }

    // The open map's settings, <Map>-i.MapSettings, once LOADMAPPROP has
    // loaded <Map>-i as File > Open does: from its file only when it is not
    // in memory, so changes not saved yet stay. Found by that exact path,
    // never by class; refusal says why there is none to use.
    struct Settings
    {
        std::string stem, path;
        Safety::Refusal refusal;
    };
    Settings OpenSettings()
    {
        Settings s;
        s.stem = MapStem();
        s.path = Objects::SettingsPath(s.stem);
        s.refusal = Objects::SettingsFileRefusal(Editor::MapFile(), s.stem);
        if (s.refusal) return s;
        // LOADMAPPROP only when they are not in memory yet: once a session.
        if (Editor::ObjectFacts(s.path).is_null()) Editor::Exec("LOADMAPPROP MAP=\"" + s.stem + "\"");
        s.refusal = Objects::SettingsRefusal(s.stem, Editor::ObjectFacts(s.path));
        return s;
    }
    // What the interface package's file holds, with the settings as the
    // editor holds them; without them, why and what the user does instead.
    Json GetMapSettings(const Json&)
    {
        auto result = LevelSnapshot::DescribeInterfacePackage();
        const auto settings = OpenSettings();
        result["path"] = settings.stem.empty() ? Json() : Json(settings.path);
        if (settings.refusal)
        {
            result["values"] = nullptr;
            result["editable"] = false;
            result["reason"] = settings.refusal.reason;
            result["message"] = settings.refusal.message;
            result["steps"] = Objects::SettingsSteps();
            return result;
        }
        const auto snapshot = Editor::InspectObject(settings.path);
        result["class"] = snapshot.at("actor").at("class");
        for (const char* key : {"values", "schema", "unavailable"}) result[key] = snapshot.at(key);
        // In memory now, whether or not the file has them yet.
        result["settingsInFile"] = result.value("settings", false);
        result["settings"] = true;
        result["editable"] = true;
        result["save"] = Objects::SaveHint(Objects::SettingsPackage(settings.stem), settings.stem);
        return result;
    }
    Json SetMapSettings(const Json& q)
    {
        const auto changes = q.contains("changes") ? q.at("changes") : Json();
        if (!changes.is_object() || changes.empty())
            Invalid("mapsettings.set takes changes, {property: value}, as mapsettings.get lists them (MapName, Modes, ModesStrings, ...).");
        const auto settings = OpenSettings();
        if (settings.refusal)
            throw Bridge::Error(settings.refusal.code, settings.refusal.message, settings.refusal.reason, {{"steps", Objects::SettingsSteps()}, {"wanted", changes}});
        return SetProperties("mapsettings.set", settings.path, changes, Before(q), Objects::SaveHint(Objects::SettingsPackage(settings.stem), settings.stem));
    }
}

void RegisterLifecycle()
{
    // Map files and builds.
    Write("map.new", NewMap);
    Write("map.open", OpenMap);
    Write("map.save", SaveMap);
    // Its dry run makes every check the real one does, so it is not Write's.
    Add("map.recover", Wrap("map.recover", RecoverMap, false));
    Write("build.all", BuildAll);
    Write("editor.quit", [](const Json& q) -> Json
    {
        RefuseUnsaved(q, "quit");
        const HWND frame = Editor::MainWindow();
        if (!frame) throw std::runtime_error("The editor's main window is not available.");
        PostMessage(frame, WM_CLOSE, 0, 0);
        return true;
    });
    Write("play.level", [](const Json&) -> Json
    {
        if (!McpBridge::Current().allowPlay)
            Refuse("Play Level over MCP is off. The user can allow it with [Mcp] AllowPlay=1 in Reloaded_Editor.ini.", "play_off");
        Editor::PlayLevel();
        return true;
    });

    // Pictures and checks.
    Read("view.screenshot", Screenshot);
    Read("mapcheck.run", [](const Json&) -> Json { return MapCheck::ToJson(MapCheck::Measure()); });
    Read("lighting.budget", [](const Json&) -> Json { return LightingBudget::Measure(); });

    // Analyses (McpAnalysisModel.h), without their windows or overlays.
    // Reachability's fill goes on in the timer between calls; these read it
    // on the same thread.
    Read("lightshadow.scan", [](const Json& q) -> Json
    {
        McpBridge::OpProgress("sampling");
        return LightShadowMap::Scan(q);
    });
    Read("reach.run", [](const Json& q) -> Json { return Reachability::StartRun(q); });
    Read("reach.status", [](const Json& q) -> Json { return Reachability::RunStatus(q); });
    Read("reach.cells", [](const Json& q) -> Json { return Reachability::RunCells(q); });
    Read("renderbudget.scan", RenderBudgetScan);

    Read("design.pieces", DesignPieces);
    Read("ge.scan", ScanGeometricEvents);

    // Packages and assets: the map's own only.
    Write("asset.texture", ImportTexture);
    Write("asset.mesh", ImportMesh);
    Write("objimport.import", ImportObj);
    Write("mesh.export", ExportMesh);
    Write("package.save", SavePackage);
    Write("interface.texture", InterfaceTexture);
    Write("minimap.apply", [](const Json& q) -> Json { return MinimapWindow::Apply(q); });
    Write("uas.build", BuildUas);
    Add("authoring.apply", [](const Json& q) -> Json { return Authoring(q, true); });
    Add("authoring.preview", [](const Json& q) -> Json { return Authoring(q, false); });
    Write("optimise.release", Release);

    // Objects that are not actors (a texture's flags, the map's settings):
    // read anywhere, written only in the map's own packages. Their writes
    // are not Write's: a dry run makes every check and writes nothing.
    Read("object.inspect", InspectObject);
    Add("object.set", Wrap("object.set", SetObject, false));
    Read("mapsettings.get", GetMapSettings);
    Add("mapsettings.set", Wrap("mapsettings.set", SetMapSettings, false));
}
}
