// object.inspect, object.set and mapsettings.get/set's pure part
// (Reloaded.Editor/McpObjectModel.h): the map-owned package rule, where the
// map's settings live and the refusals when they are not there, and a change
// made ready for the engine against tests/mcp/fixtures/mapsettings.get.json
// (an SMapSettings as the wiki describes it). Run from the repository root.
#include "../Reloaded.Editor/McpObjectModel.h"
#include <fstream>
#include <iostream>
#include <source_location>
using namespace Mcp;
namespace O=Mcp::Objects;
using Json=Workflow::Json;
int checks=0;
void Check(bool value,const char* message,std::source_location where=std::source_location::current())
{
    ++checks;
    if(!value)throw std::runtime_error(std::string(message)+" (line "+std::to_string(where.line())+")");
}
// The bridge error a call throws: its code and message, or "" when it returns.
template<class F> std::pair<std::string,std::string> Thrown(F f)
{
    try{f();}
    catch(const Bridge::Error& e){return {e.code,e.what()};}
    return {};
}
bool Has(const std::string& text,const std::string& part){return text.find(part)!=std::string::npos;}
Json Fixture()
{
    std::ifstream in("tests/mcp/fixtures/mapsettings.get.json");
    if(!in)throw std::runtime_error("Run from the repository root: tests/mcp/fixtures/mapsettings.get.json");
    return Json::parse(in);
}

void Ownership()
{
    Check(O::Package("NEWD_TXT.Walls.Brick")=="NEWD_TXT" && O::Package("NEWD-i.MapSettings")=="NEWD-i","the first part of the path is the package");
    Check(O::Package("Brick").empty() && O::Package(".Brick").empty() && O::Package("NEWD_TXT.").empty() && O::Package("").empty(),"a path that names no object in a package");
    auto reason=[](const std::string& path,const std::string& stem){return O::ObjectRefusal(path,stem).reason;};
    for(const char* path:{"MyLevel.Texture0","mylevel.Group.Shader3","NEWD_TXT.Walls.Brick","newd_stm.Crate","NEWD-i.MapSettings","newd-I.Menu","Amb_NEWD.Wind"})
        Check(!O::ObjectRefusal(path,"NEWD"),(std::string("the map's own: ")+path).c_str());
    Check(reason("Engine.DefaultTexture","NEWD")=="not_map_owned" && reason("SCCT_Generic.Walls.Brick","NEWD")=="not_map_owned","a stock package is refused");
    Check(reason("NEWD.MyLevel.LevelInfo0","NEWD")=="not_map_owned","the map's file loaded as a package is not the open map");
    Check(reason("NEWDX_TXT.Brick","NEWD")=="not_map_owned" && reason("XNEWD_TXT.Brick","NEWD")=="not_map_owned","another map's packages are refused");
    const auto stock=O::ObjectRefusal("Engine.DefaultTexture","NEWD");
    Check(stock.code==Bridge::Code::Refused && Has(stock.message,"Engine.DefaultTexture") && Has(stock.message,"NEWD_<name>") && Has(stock.message,"Amb_NEWD"),"the refusal names the object and the map's packages");
    Check(!O::ObjectRefusal("MyLevel.Texture0",""),"MyLevel is the map's before its first save");
    Check(reason("NEWD_TXT.Brick","")=="unsaved_map" && reason("Engine.DefaultTexture","")=="unsaved_map","before the first save no other package is the map's");
    for(const char* path:{"Brick","NEWD_TXT.","NEWD_TXT.Brick\"x","NEWD_TXT.A\nB"})
        Check(O::ObjectRefusal(path,"NEWD").code==Bridge::Code::Invalid,(std::string("not an object path: ")+path).c_str());
    Check(O::ObjectRefusal(std::string(401,'a')+".b","NEWD").code==Bridge::Code::Invalid,"a path too long for the editor");
    Check(Has(O::SaveHint("MyLevel","NEWD"),"map.save") && Has(O::SaveHint("NEWD-i","NEWD"),"NEWD-i.utc") && Has(O::SaveHint("Amb_NEWD","NEWD"),"Sound Browser") &&
          O::SaveHint("NEWD_TXT","NEWD")=="package.save {package: \"NEWD_TXT\"}","how each package is kept");
}

void Settings()
{
    Check(O::SettingsPackage("NEWD")=="NEWD-i" && O::SettingsPath("NEWD")=="NEWD-i.MapSettings","the settings object's exact path");
    Check(O::SettingsSteps().size()==4 && Has(O::SettingsSteps()[1].get<std::string>(),"Map Settings"),"the manual steps");
    const auto file="C:\\Games\\SCCT Versus\\Packages\\MapsEd\\NEWD.sdc";
    Check(!O::SettingsFileRefusal(file,"NEWD"),"a saved map has a name its settings go by");
    const auto unsaved=O::SettingsFileRefusal("","");
    Check(unsaved.code==Bridge::Code::Refused && unsaved.reason=="unsaved_map" && Has(unsaved.message,"map.save") && Has(unsaved.message,"editor_restart"),"an unsaved map: save, then restart");
    Check(O::SettingsFileRefusal("C:\\Games\\SCCT Versus\\Packages\\MapsEd\\Auto3.sdc","Auto3").reason=="unsaved_map","an autosave's settings are not the map's");
    Check(O::SettingsFileRefusal("C:\\Games\\SCCT Versus\\Packages\\MapsEd\\Autoplay.sdc","Autoplay").reason=="unsaved_map","nor Play Level's copy's");
    Check(O::SettingsFileRefusal("C:\\Games\\SCCT Versus\\System\\ReloadedEditor\\Backups\\NEWD.20261128-101010.sdc","NEWD.20261128-101010").reason=="unsaved_map","nor a kept backup's");
    Check(O::SettingsFileRefusal("C:\\Maps\\My Map.sdc","My Map").reason=="unsaved_map","a name the console cannot hand on");

    const auto none=O::SettingsRefusal("NEWD",Json());
    Check(none.code==Bridge::Code::Refused && none.reason=="no_map_settings","no MapSettings in <Map>-i yet");
    Check(Has(none.message,"NEWD-i") && Has(none.message,"editor_restart") && Has(none.message,"Map Settings"),"it says to restart, or to open Map Settings once");
    const Json found{{"path","NEWD-i.MapSettings"},{"class","SBase.SMapSettings"},{"outer","NEWD-i"},{"lineage",Json::array({"SMapSettings","Object"})}};
    Check(!O::SettingsRefusal("NEWD",found),"the map's SMapSettings");
    auto with=[&](const char* key,const Json& value){auto f=found;f[key]=value;return O::SettingsRefusal("NEWD",f);};
    Check(!with("path","newd-I.mapsettings") && !with("outer","newd-i"),"names in any case, as the engine finds them");
    Check(!with("lineage",Json::array({"SMapSettingsEx","SMapSettings","Object"})),"a subclass of SMapSettings");
    const auto texture=with("lineage",Json::array({"Texture","Material","Object"}));
    Check(texture.reason=="no_map_settings" && Has(texture.message,"SBase.SMapSettings"),"an object of another class at that path is not the settings");
    Check(with("outer","Other").reason=="no_map_settings" && with("outer",Json()).reason=="no_map_settings","nor one in another package");
    Check(with("path","Other-i.MapSettings").reason=="no_map_settings","nor another map's");
}

void Changes()
{
    const auto got=Fixture();
    const std::string path="NEWD-i.MapSettings";
    // What the level spec compiler writes: some fields of each mode, text quoted.
    const Json given{{"MapName","\"VERSUS STARTER\""},
                     {"Modes",Json::array({{{"GameModeId","GM_Multi"},{"RespawnTime","10"},{"TimeLimit","10"},{"SpiesLives","0"},{"SentriesLives","0"}},
                                           {{"GameModeId","GM_DiskHunt"},{"RespawnTime","10"},{"TimeLimit","10"},{"SpiesLives","0"},{"SentriesLives","0"},{"ScoreLimit","5"},{"Handicap","6"},{"NumDisksMax","6"}}})},
                     {"ModesStrings",Json::array({{{"ExplicationModeSpy","\"\""},{"ExplicationModeSentry","\"\""},{"ExpliModeInBriefSpy","\"\""},{"ExpliModeInBriefSentry","\"\""},
                                                   {"LegendModeInBriefSpy","\"Story.\""},{"LegendModeInBriefSentry","\"Story.\""}},
                                                  {{"ExplicationModeSpy","\"\""},{"ExplicationModeSentry","\"\""},{"ExpliModeInBriefSpy","\"\""},{"ExpliModeInBriefSentry","\"\""},
                                                   {"LegendModeInBriefSpy","\"Disks.\""},{"LegendModeInBriefSentry","\"Disks.\""}}})}};
    const auto p=O::Prepare(got,given,path);
    const auto& modes=p.changes.at("Modes");
    Check(modes.size()==2 && modes[0].size()==8 && modes[1].size()==8,"every Modes entry has every field");
    Check(modes[0].at("Handicap")=="6" && modes[0].at("ScoreLimit")=="4" && modes[0].at("NumDisksMax")=="8","fields left out keep the value at the same place");
    Check(modes[1].at("Handicap")=="6" && modes[1].at("ScoreLimit")=="5","given fields are written");
    Check(p.filled==std::vector<std::string>({"Modes[0].Handicap","Modes[0].NumDisksMax","Modes[0].ScoreLimit"}),"the filled fields are listed by where");
    Check(p.before.at("MapName")=="\"New Map\"" && p.before.at("Modes").size()==1 && p.before.size()==3,"before holds what is replaced");
    Check(p.changes.at("ModesStrings")[1].at("LegendModeInBriefSpy")=="\"Disks.\"","index-aligned strings");

    // A new entry with no value at its place takes the defaults.
    const auto fresh=O::Prepare(got,{{"Modes",Json::array({got.at("values").at("Modes")[0],{{"GameModeId","GM_DeathMatch"}}})}},path);
    Check(fresh.changes.at("Modes")[1].at("TimeLimit")=="0" && fresh.changes.at("Modes")[1].at("Handicap")=="0" && fresh.filled.size()==7,"defaults for a new entry");
    // What an agent types: any case, numbers, true/false, plain text.
    const auto typed=O::Prepare(got,{{"mapname","AQUA"},{"IsAmateur",true},{"Modes",Json::array({{{"GameModeId","gm_deathmatch"},{"RespawnTime",7.5},{"TimeLimit",12.0},{"SpiesLives",4}}})}},path);
    Check(typed.changes.at("MapName")=="\"AQUA\"" && typed.changes.at("IsAmateur")=="True","plain text quoted, true as True, named as the object has it");
    Check(typed.changes.at("Modes")[0].at("RespawnTime")=="7.5" && typed.changes.at("Modes")[0].at("TimeLimit")=="12" && typed.changes.at("Modes")[0].at("SpiesLives")=="4","numbers as text");
    Check(O::Prepare(got,{{"LegendMap","\"A|B\""}},path).changes.at("LegendMap")=="\"A|B\"","quoted text stays as it is");
    Check(O::Prepare(got,{{"IsAmateur","1"}},path).changes.at("IsAmateur")=="True" && O::Prepare(got,{{"IsAmateur",0}},path).changes.at("IsAmateur")=="False",
          "a flag's 1 or 0, as the wiki writes bClimbable");
    Check(O::Prepare(got,{{"MapName",5}},path).changes.at("MapName")=="\"5\"","a number given to a text property is quoted text");

    auto code=[&](const Json& properties){return Thrown([&]{O::Prepare(got,properties,path);});};
    const auto unknown=code({{"MapTitle","\"X\""}});
    Check(unknown.first==Bridge::Code::Invalid && Has(unknown.second,"no editable property MapTitle") && Has(unknown.second,"ModesStrings"),"an unknown property lists the editable ones");
    const auto field=code({{"Modes",Json::array({{{"GameMode","GM_Multi"}}})}});
    Check(field.first==Bridge::Code::Invalid && Has(field.second,"Modes[0] has no field GameMode") && Has(field.second,"GameModeId"),"an unknown field lists the struct's fields");
    const auto choice=code({{"Modes",Json::array({{{"GameModeId","GM_Story"}}})}});
    Check(choice.first==Bridge::Code::Invalid && Has(choice.second,"Modes: "),"a value the schema does not allow, named by property");
    Check(code({{"Modes",Json::array({{{"GameModeId","GM_Multi"},{"SpiesLives","many"}}})}}).first==Bridge::Code::Invalid,"text where a number goes");
    Check(code({{"Modes","GM_Multi"}}).first==Bridge::Code::Invalid && code({{"Modes",Json::array({"GM_Multi"})}}).first==Bridge::Code::Invalid,"a list of objects");
    Check(code(Json::object()).first==Bridge::Code::Invalid && code(Json::array()).first==Bridge::Code::Invalid,"nothing to set");
    Check(code({{"MapName","\"A\""},{"mapname","\"B\""}}).first==Bridge::Code::Invalid,"a property twice");
    auto broken=got;broken["unavailable"]={{"Thumbnail","Unsupported property type: MapProperty"}};
    const auto out=Thrown([&]{O::Prepare(broken,{{"thumbnail","x"}},path);});
    Check(out.first==Bridge::Code::Invalid && Has(out.second,"Thumbnail cannot be read or written") && Has(out.second,"MapProperty"),"a property the bridge cannot read says why");

    // before: all the values read, or only those changed.
    const auto& values=got.at("values");
    Check(O::Changed(values,Json()).empty() && O::Changed(values,values).empty() && O::Changed(values,{{"MapName","\"New Map\""}}).empty(),"nothing changed");
    Check(O::Changed(values,{{"mapname","\"New Map\""}}).empty(),"names in any case");
    Check(O::Changed(values,{{"MapName","\"Old\""}})=="MapName" && O::Changed(values,{{"Gone","1"}})=="Gone","a changed or missing value");
}

void Outcomes()
{
    const auto got=Fixture();
    const std::string path="NEWD-i.MapSettings";
    const auto p=O::Prepare(got,{{"MapName","NEW"}},path);
    const auto dry=O::Outcome("mapsettings.set",path,p,got.at("values"),true,"map.save");
    Check(dry.at("dryRun")==true && dry.at("changes").at("MapName")=="\"NEW\"" && dry.at("before").at("MapName")=="\"New Map\"" && !dry.contains("after"),"a dry run says what it would write");
    Check(Has(dry.at("note").get<std::string>(),"nothing was changed") && Has(dry.at("note").get<std::string>(),"MapName"),"its note, for the approval window's row");
    auto now=got.at("values");now["MapName"]="\"NEW\"";
    const auto done=O::Outcome("mapsettings.set",path,p,now,false,"map.save");
    Check(done.at("after").at("MapName")=="\"NEW\"" && done.at("before").at("MapName")=="\"New Map\"" && !done.contains("dryRun"),"before and after");
    Check(done.at("revert")==Json({{"op","mapsettings.set"},{"args",{{"changes",{{"MapName","\"New Map\""}}}}}}),"revert puts the settings back");
    Check(Has(done.at("note").get<std::string>(),"Undo") && Has(done.at("note").get<std::string>(),"map.save"),"it says Undo may not reach it, and how to keep it");
    const auto set=O::Outcome("object.set","NEWD_TXT.Brick",p,now,false,"package.save");
    Check(set.at("revert").at("args").at("path")=="NEWD_TXT.Brick" && set.at("revert").at("args").at("properties").at("MapName")=="\"New Map\"","object.set's revert names the object");
}

void Policies()
{
    for(const char* op:{"object.set","mapsettings.set"})
    {
        const auto* policy=Bridge::FindPolicy(op);
        Check(policy && policy->policy==Bridge::Policy::File && !policy->joinable && Bridge::PreviewsItself(op),"a file op whose dry run makes its checks");
    }
    for(const char* op:{"object.inspect","mapsettings.get"})Check(Bridge::FindPolicy(op) && Bridge::FindPolicy(op)->policy==Bridge::Policy::Read && !Bridge::PreviewsItself(op),"reads");
}

int main()
{
    try{Ownership();Settings();Changes();Outcomes();Policies();}
    catch(const std::exception& e){std::cerr<<"McpObjectModelTests FAILED: "<<e.what()<<"\n";return 1;}
    std::cout<<"McpObjectModelTests passed ("<<checks<<" checks)\n";
    return 0;
}
