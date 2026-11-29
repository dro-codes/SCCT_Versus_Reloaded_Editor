// The MCP server end to end over strings: the handshake, lists, tool calls
// against a FakeBridge, resources, prompts, progress, cancellation and errors.
// Builds without the other agents' tools (only the session, query and escape
// tools and the resources are registered), so it needs no stubs.
#include "../Reloaded.Editor.Mcp/McpServer.h"
#include "../Reloaded.Editor.Mcp/FakeBridge.h"
#include "../Reloaded.Editor.Mcp/BridgeClient.h"
#include "../Reloaded.Editor.Mcp/Tools/Common.h"
#include "../Reloaded.Editor.Mcp/Embedded.h"
#include "../Reloaded.Editor/McpAnalysisModel.h"
#include "../Reloaded.Editor.Mcp/ImageCodec.h"
#include "../Reloaded.Editor/McpGeScanModel.h"
#include <atomic>
#include <chrono>
#include <fstream>
#include <iostream>
#include <source_location>
#include <sstream>
using namespace Mcp;
void Check(bool value,const char* message,std::source_location where=std::source_location::current())
{
    if(!value)throw std::runtime_error(std::string(message)+" (line "+std::to_string(where.line())+")");
}

// A test tool that blocks until released or cancelled.
struct Gate
{
    std::mutex m;std::condition_variable cv;bool open=false;std::atomic<bool> started{false};std::atomic<int> runs{0};
    void Open(){{std::lock_guard<std::mutex> g(m);open=true;}cv.notify_all();}
    void Wait(){++runs;started=true;std::unique_lock<std::mutex> g(m);cv.wait(g,[&]{return open;});}
};

struct Harness
{
    FakeBridge fake;
    Registry registry;
    Gate gate;
    std::atomic<int> cancels{0},resumes{0};
    std::mutex m;
    std::vector<Json> out;
    std::filesystem::path dir;
    std::unique_ptr<Server> server;
    int next=1;
    explicit Harness(const std::string& version="2025-06-18",bool initialise=true)
    {
        dir=std::filesystem::temp_directory_path()/("mcp-server-tests-"+std::to_string(reinterpret_cast<uintptr_t>(this)));
        std::filesystem::create_directories(dir);
        RegisterSessionTools(registry);RegisterQueryTools(registry);RegisterEscapeTools(registry);RegisterResources(registry);
        Tool block;block.name="test_block";block.description="Blocks until the test releases it.";block.readOnly=true;
        block.run=[this](const Json&,ToolContext& c){c.progress(1,2,"waiting");gate.Wait();return Ok({{"released",true}});};
        registry.Add(block);
        Tool fail;fail.name="test_throw";fail.description="Throws a bridge error.";fail.readOnly=true;
        fail.run=[](const Json&,ToolContext&)->ToolResult{throw Bridge::Error(Bridge::Code::Busy,"The editor is busy.","modal");};
        registry.Add(fail);
        Prompt p;p.name="versus_starter";p.title="Starter";p.description="A starter level.";p.arguments={{"theme","What it looks like.",true}};
        p.messages=[](const Json& a,ToolContext&){return Json::array({{{"role","user"},{"content",{{"type","text"},{"text","Build a "+a.at("theme").get<std::string>()+" map."}}}}});};
        registry.Add(p);
        ServerOptions o;o.systemDir=dir;o.workDir=dir/"work";o.version="test-1";
        o.cancel=[this]{++cancels;gate.Open();};o.resume=[this]{++resumes;};
        server=std::make_unique<Server>(registry,fake,o,[this](const std::string& line)
        {
            Check(line.find('\n')==std::string::npos,"one message per line");
            std::lock_guard<std::mutex> g(m);out.push_back(Json::parse(line));
        });
        if(initialise)
        {
            auto init=Request("initialize",{{"protocolVersion",version},{"capabilities",Json::object()},{"clientInfo",{{"name","tests"},{"version","1"}}}});
            Check(init.contains("result"),"initialize answers");
            Send({{"jsonrpc","2.0"},{"method","notifications/initialized"}});
        }
    }
    ~Harness(){gate.Open();server.reset();std::error_code e;std::filesystem::remove_all(dir,e);}
    void Send(const Json& message){server->Handle(message.dump());}
    Json Find(const Json& id)
    {
        std::lock_guard<std::mutex> g(m);
        for(const auto& message:out)if(message.contains("id") && message.at("id")==id && (message.contains("result") || message.contains("error")))return message;
        return Json();
    }
    Json Request(const std::string& method,const Json& params=Json::object(),Json id=Json())
    {
        if(id.is_null())id=next++;
        Send({{"jsonrpc","2.0"},{"id",id},{"method",method},{"params",params}});
        server->Wait();
        return Find(id);
    }
    Json Result(const std::string& method,const Json& params=Json::object())
    {
        auto reply=Request(method,params);
        if(!reply.contains("result"))throw std::runtime_error(method+" failed: "+reply.dump());
        return reply.at("result");
    }
    Json Call(const std::string& tool,const Json& arguments=Json::object(),Json meta=Json())
    {
        Json params{{"name",tool},{"arguments",arguments}};
        if(!meta.is_null())params["_meta"]=meta;
        return Result("tools/call",params);
    }
    std::vector<Json> Notes(const std::string& method)
    {
        std::lock_guard<std::mutex> g(m);std::vector<Json> notes;
        for(const auto& message:out)if(message.value("method",std::string())==method)notes.push_back(message);
        return notes;
    }
    void Clear(){std::lock_guard<std::mutex> g(m);out.clear();}
};
std::string Text(const Json& result){return result.at("content")[0].at("text").get<std::string>();}
Json OpenState(){return {{"open",true},{"level",7},{"generation",2},{"revision",11},{"mapFile",""},{"mapKey","unsaved:7:2"},{"map","unsaved:7:2"},{"dirty",false},{"canUndo",true},{"canRedo",false}};}

void Handshake()
{
    Harness h("2025-06-18",false);
    auto init=h.Result("initialize",{{"protocolVersion","2025-06-18"},{"capabilities",Json::object()},{"clientInfo",{{"name","x"}}}});
    Check(init.at("protocolVersion")=="2025-06-18","version kept");
    Check(init.at("serverInfo").at("name")=="scct-reloaded" && init.at("serverInfo").at("title")=="SCCT Versus Reloaded Editor (RE+)" && init.at("serverInfo").at("version")=="test-1","server info");
    Check(init.at("capabilities").at("tools").at("listChanged")==true && init.at("capabilities").at("resources").at("subscribe")==true && init.at("capabilities").contains("logging"),"capabilities");
    const auto instructions=init.at("instructions").get<std::string>();
    for(const char* step:{"editor_status","scct://wiki/index","scct://rules","level_spec_validate","level_build","map_validate","map_file"})
        Check(instructions.find(step)!=std::string::npos,"instructions walk through the workflow");
    Check(h.Result("initialize",{{"protocolVersion","1999-01-01"}}).at("protocolVersion")=="2025-06-18","unknown versions get 2025-06-18");
    Check(h.Result("initialize",{{"protocolVersion","2024-11-05"}}).at("protocolVersion")=="2024-11-05","old versions kept");
    Check(h.Result("ping").empty(),"ping");
    h.Send({{"jsonrpc","2.0"},{"method","notifications/initialized"}});
    Check(h.out.size()==4,"notifications get no reply");
}
void Errors()
{
    Harness h;
    h.server->Handle("{not json");
    auto parse=h.Find(nullptr);
    Check(parse.at("error").at("code")==-32700,"parse error with a null id");
    h.Clear();
    h.Send({{"id","no-version"},{"method","ping"}});
    Check(h.Find("no-version").at("error").at("code")==-32600,"invalid request");
    Check(h.Request("no/such").at("error").at("code")==-32601,"unknown method");
    Check(h.Request("tools/call",{{"name","no_such_tool"}}).at("error").at("code")==-32602,"unknown tool is a protocol error");
    Check(h.Request("tools/call",{{"arguments",Json::object()}}).at("error").at("code")==-32602,"tool name required");
    Check(h.Request("logging/setLevel",{{"level","loud"}}).at("error").at("code")==-32602,"bad log level");
    Check(h.Request("logging/setLevel",{{"level","warning"}}).contains("result"),"log level set");
    Check(h.Request("resources/read",{{"uri","scct://nothing"}}).at("error").at("code")==-32002,"unknown resource");
    Check(h.Request("prompts/get",{{"name","versus_starter"}}).at("error").at("code")==-32602,"missing prompt argument");
    // Tool failures are results the agent reads, never protocol errors.
    auto missing=h.Call("map_query",Json::object());
    Check(missing.at("isError")==true && Text(missing).find("arguments.what is required")!=std::string::npos,"schema checked before the tool runs");
    auto unknown=h.Call("map_query",{{"what","summary"},{"colour","red"}});
    Check(unknown.at("isError")==true && Text(unknown).find("colour is not a known field")!=std::string::npos,"unknown argument named");
    auto busy=h.Call("test_throw");
    Check(busy.at("isError")==true && busy.at("structuredContent").at("code")=="busy" && busy.at("structuredContent").at("retryable")==true,"bridge errors keep their code");
    Check(Text(busy).find("A dialog is open in the editor")!=std::string::npos,"busy reasons explained");
    // 2025-06-18 has no batches: one error, nothing run.
    h.Clear();
    h.server->Handle(R"([{"jsonrpc":"2.0","id":"b1","method":"ping"},{"jsonrpc":"2.0","id":"b2","method":"ping"}])");
    Check(h.Find("b1").is_null() && h.Find("b2").is_null() && h.Find(nullptr).at("error").at("code")==-32600,"batches are refused from 2025-06-18");
    // Prompt arguments the prompt does not take are the caller's mistake.
    auto extra=h.Request("prompts/get",{{"name","versus_starter"},{"arguments",{{"theme","harbour"},{"colour","red"}}}});
    Check(extra.at("error").at("code")==-32602 && extra.at("error").at("message").get<std::string>().find("no argument \"colour\"")!=std::string::npos,"an unknown prompt argument is invalid params");
    Check(h.Request("prompts/get",{{"name","versus_starter"},{"arguments",{{"theme",5}}}}).at("error").at("code")==-32602,"prompt arguments are strings");
    // A required argument given blank is missing, and the error names it.
    const auto blank=h.Request("prompts/get",{{"name","versus_starter"},{"arguments",{{"theme","   "}}}});
    Check(blank.at("error").at("code")==-32602 && blank.at("error").at("message").get<std::string>().find("\"theme\"")!=std::string::npos,
          ("a blank required argument is invalid params naming it: "+blank.dump()).c_str());
    // A missing actor is a missing resource.
    h.fake.On("actors.query",Json{{"actors",Json::array()},{"total",0}});
    Check(h.Request("resources/read",{{"uri","scct://map/actor/MyLevel.Nothing7"}}).at("error").at("code")==-32002,"a missing actor resource is not found");
}
// 2025-03-26 batches come back as one array, queued requests included.
void Batches()
{
    Harness h("2025-03-26");
    h.fake.On("log.tail",Json{{"lines",Json::array()},{"last",3}});
    h.Clear();
    h.server->Handle(R"([{"jsonrpc":"2.0","id":"b1","method":"ping"},{"jsonrpc":"2.0","id":"b2","method":"tools/call","params":{"name":"editor_log","arguments":{}}},)"
                     R"({"jsonrpc":"2.0","method":"notifications/initialized"},{"jsonrpc":"2.0","id":"b3","method":"no/such"}])");
    h.server->Wait();
    std::lock_guard<std::mutex> g(h.m);
    Check(h.out.size()==1 && h.out[0].is_array() && h.out[0].size()==3,("one array of three replies: "+std::string(h.out.empty()?"":h.out[0].dump().substr(0,300))).c_str());
    std::set<std::string> ids;
    for(const auto& reply:h.out[0])ids.insert(reply.at("id").get<std::string>());
    Check(ids==std::set<std::string>({"b1","b2","b3"}),"every request of the batch answered, the notification not");
    for(const auto& reply:h.out[0])if(reply.at("id")=="b2")Check(reply.at("result").at("isError")==false,"the queued tool call ran");
}
void Lists()
{
    Harness h;
    auto tools=h.Result("tools/list").at("tools");
    std::set<std::string> names;
    for(const auto& t:tools)
    {
        names.insert(t.at("name").get<std::string>());
        Check(t.at("inputSchema").at("type")=="object","object input schemas");
        Check(t.at("description").get<std::string>().size()>20,"every tool explains itself");
        Check(t.contains("annotations") && t.at("annotations").contains("readOnlyHint"),"annotations");
    }
    for(const char* name:{"editor_status","editor_launch","editor_restart","editor_undo","approval_wait","editor_log","map_file","map_recover","map_build",
                          "map_query","view_screenshot","plan_render","actors_edit","map_changes_apply","workflow_request","editor_exec"})
        Check(names.count(name)!=0,"tool listed");
    for(const auto& t:tools)
    {
        if(t.at("name")=="map_query")Check(t.at("annotations").at("readOnlyHint")==true && t.at("title")=="Read the map","map_query is read-only");
        if(t.at("name")=="actors_edit")Check(t.at("annotations").at("destructiveHint")==true && t.contains("outputSchema"),"actors_edit is destructive and has an output schema");
        if(t.at("name")=="map_file")Check(t.at("inputSchema").at("properties").contains("dryRun") && t.at("inputSchema").at("properties").contains("label"),"mutating tools take dryRun and label");
    }
    Harness old("2024-11-05");
    const auto oldTools=old.Result("tools/list").at("tools");
    for(const auto& t:oldTools)Check(!t.contains("outputSchema") && !t.contains("annotations") && !t.contains("title"),"2024-11-05 shape");

    auto resources=h.Result("resources/list").at("resources");
    std::set<std::string> uris;
    for(const auto& r:resources)uris.insert(r.at("uri").get<std::string>());
    for(const char* uri:{"scct://rules","scct://editor/state","scct://map/summary","scct://map/validation","scct://map/spec","scct://map/screenshot/latest"})
        Check(uris.count(uri)!=0,"resource listed");
    auto templates=h.Result("resources/templates/list").at("resourceTemplates");
    std::set<std::string> patterns;
    for(const auto& r:templates)patterns.insert(r.at("uriTemplate").get<std::string>());
    Check(patterns.count("scct://wiki/{page}") && patterns.count("scct://schema/{name}") && patterns.count("scct://examples/{name}") && patterns.count("scct://map/actor/{path}"),"templates listed");

    auto prompts=h.Result("prompts/list").at("prompts");
    Check(prompts.size()==1 && prompts[0].at("name")=="versus_starter" && prompts[0].at("arguments")[0].at("required")==true,"prompts listed");
    auto prompt=h.Result("prompts/get",{{"name","versus_starter"},{"arguments",{{"theme","harbour"}}}});
    Check(prompt.at("messages")[0].at("content").at("text")=="Build a harbour map." && prompt.at("description")=="A starter level.","prompt messages");
}
void Status()
{
    Harness h;
    h.fake.On("editor.state",OpenState());
    auto status=h.Call("editor_status");
    Check(status.at("isError")==false && status.at("structuredContent").at("connected")==true,"connected");
    Check(status.at("structuredContent").at("bridge").at("pid")==4242 && status.at("structuredContent").at("state").at("revision")==11,"bridge and state");
    Check(Text(status).find("Connected to RE+ test")!=std::string::npos && Text(status).find("an unsaved map")!=std::string::npos,"summary line");
    Check(status.at("structuredContent").at("settings").at("enabled")==false,"INI read (absent here)");
    h.fake.connected=false;
    auto offline=h.Call("editor_status");
    Check(offline.at("isError")==false && offline.at("structuredContent").at("connected")==false,"not connected is a status, not an error");
    Check(offline.at("structuredContent").at("error").at("code")=="not_connected","why");
    h.fake.connected=true;
    auto chosen=h.Call("editor_status",{{"pid",9999}});
    Check(chosen.at("isError")==true,"an unknown pid is refused");
    h.Call("editor_status",{{"pid",4242}});
    Check(h.fake.selected==4242,"pid selects the editor");
    // Structured content is only for clients that speak 2025-06-18.
    Harness legacy("2025-03-26");
    legacy.fake.On("editor.state",OpenState());
    auto old=legacy.Call("editor_status");
    Check(!old.contains("structuredContent") && Text(old).find("\"connected\": true")!=std::string::npos,"text carries the JSON for old clients");
}
void Queries()
{
    Harness h;
    h.fake.On("editor.state",OpenState());
    Json actors=Json::array();
    for(int i=0;i<3;++i)actors.push_back({{"path","MyLevel.PlayerStart"+std::to_string(i)},{"class","Engine.PlayerStart"},{"name","PlayerStart"+std::to_string(i)}});
    actors.push_back({{"path","MyLevel.Light1"},{"class","Engine.Light"},{"name","Light1"}});
    h.fake.On("actors.query",Json{{"actors",actors},{"total",4}});
    Json objectives=Json::array();
    for(int i=0;i<3;++i)objectives.push_back({{"path","MyLevel.PlayerStart"+std::to_string(i)},{"class","Engine.PlayerStart"},{"kind","Player start"},{"team",i==2?"1":"0"}});
    objectives.push_back({{"path","MyLevel.SMission0"},{"class","SBase.SMission"},{"kind","Mission"},{"name","Main"},{"objectives",{"MyLevel.SObjective0"}},{"minimum",1}});
    objectives.push_back({{"path","MyLevel.SObjective0"},{"class","SBase.SObjective"},{"kind","Objective"},{"name","Hack"},{"tag","Hack"}});
    objectives.push_back({{"path","MyLevel.SComputerObjectiveTrigger0"},{"class","SBase.SComputerObjectiveTrigger"},{"kind","Computer terminal"},{"tag","Terminal"}});
    h.fake.On("objective.actors",objectives);
    h.fake.On("security.actors",Json::array({{{"path","MyLevel.SAlarm0"},{"kind","Alarm"}}}));
    h.fake.On("camera.snapshot",Json::array({{{"actor",{{"path","MyLevel.SCamNetwork0"}}},{"values",{{"bFirstCam","True"}}},{"schema",Json::object()}}}));
    auto summary=h.Call("map_query",{{"what","summary"}});
    const auto& s=summary.at("structuredContent");
    Check(summary.at("isError")==false && s.at("actors").at("total")==4 && s.at("actors").at("classes").at("Engine.PlayerStart")==3,"actor counts");
    Check(s.at("spawns").at("spy")==2 && s.at("spawns").at("merc")==1,"spawns per team");
    Check(s.at("story").at("missions").size()==1 && s.at("story").at("objectives")==1 && s.at("story").at("devices").at("Computer terminal")==1,"story");
    Check(s.at("cameras").at("count")==1 && s.at("cameras").at("firstCams")==1 && s.at("security").at("Alarm")==1,"cameras and security");
    Check(!s.at("notes").empty() && Text(summary).find("spawns 2 spy / 1 merc")!=std::string::npos,"too few spawns noted");

    auto listed=h.Call("map_query",{{"what","actors"},{"classes",{"Engine.Light"}},{"fields","all"},{"limit",50}});
    const auto* query=h.fake.Last("actors.query");
    Check(listed.at("isError")==false && query->args.at("classes")[0]=="Engine.Light" && query->args.at("fields")=="all" && query->args.at("limit")==50,"filters passed through");

    h.fake.On("magic.inspect",Json{{"actor",{{"path","MyLevel.Light1"},{"class","Engine.Light"}}},{"values",{{"LightBrightness","64"}}},{"schema",{{"LightBrightness",Json::object()}}}});
    h.fake.On("connections",Json::array({{{"from","MyLevel.Light1"},{"to","Lamp"},{"resolved",false}}}));
    auto actor=h.Call("map_query",{{"what","actor"},{"actor","light1"}});
    Check(actor.at("isError")==false && actor.at("structuredContent").at("values").at("LightBrightness")=="64","actor by name");
    Check(!actor.at("structuredContent").contains("schema") && actor.at("structuredContent").at("links").size()==1,"schema left out unless asked");
    Check(h.fake.Last("magic.inspect")->args.at("actor").at("class")=="Engine.Light","resolved identity used");
    auto none=h.Call("map_query",{{"what","actor"},{"actor","Nothing9"}});
    Check(none.at("isError")==true && Text(none).find("No actor named")!=std::string::npos,"missing actor explained");

    // Map Settings as mapsettings.get answers (tests/mcp/fixtures), and an object by path.
    Json got;
    {std::ifstream in("tests/mcp/fixtures/mapsettings.get.json");Check(in.good(),"run from the repository root: tests/mcp/fixtures/mapsettings.get.json");got=Json::parse(in);}
    h.fake.On("mapsettings.get",got);
    auto settings=h.Call("map_query",{{"what","mapsettings"}});
    Check(settings.at("isError")==false && settings.at("structuredContent").at("values").at("Modes")[0].at("GameModeId")=="GM_DiskHunt","Map Settings values");
    Check(!settings.at("structuredContent").contains("schema") && Text(settings).find("NEWD-i.MapSettings")!=std::string::npos,"schema left out unless asked; the object named");
    Check(h.Call("map_query",{{"what","mapsettings"},{"includeSchema",true}}).at("structuredContent").at("schema").at("Modes").at("kind")=="ArrayProperty","includeSchema gives the schema");
    h.fake.Clear("mapsettings.get");
    h.fake.On("mapsettings.get",Json{{"package","NEWD-i"},{"saved",false},{"settings",false},{"values",nullptr},{"editable",false},{"reason","no_map_settings"},
                                     {"message","NEWD-i has no MapSettings yet."},{"steps",Json::array({"Save.","Reopen."})}});
    auto missingSettings=h.Call("map_query",{{"what","mapsettings"}});
    Check(missingSettings.at("isError")==false && Text(missingSettings).find("No Map Settings to read (no_map_settings): NEWD-i has no MapSettings yet.")!=std::string::npos,"why there are none");
    h.fake.On("object.inspect",Json{{"actor",{{"path","NEWD_TXT.Walls.Brick"},{"class","Engine.Texture"}}},{"values",{{"bClimbable","False"},{"bMasked","False"}}},
                                    {"schema",{{"bClimbable",{{"kind","BoolProperty"}}}}},{"writable",true},{"save","package.save {package: \"NEWD_TXT\"}"}});
    auto object=h.Call("map_query",{{"what","object"},{"path","NEWD_TXT.Walls.Brick"}});
    Check(object.at("isError")==false && h.fake.Last("object.inspect")->args.at("path")=="NEWD_TXT.Walls.Brick","object.inspect by path");
    Check(Text(object).find("2 editable properties")!=std::string::npos && Text(object).find("object.set")!=std::string::npos && !object.at("structuredContent").contains("schema"),"what can change it");
    Check(h.Call("map_query",{{"what","object"}}).at("isError")==true,"object needs path");

    h.fake.On("design.scene",Json::array({{{"path","MyLevel.Brush3"},{"class","Engine.Brush"},{"csg",2},{"edges",{{{0,0,0},{256,0,0}},{{256,0,0},{256,128,64}}}}},
                                           {{"path","MyLevel.Light1"},{"class","Engine.Light"},{"position",{10,20,30}}}}));
    auto design=h.Call("map_query",{{"what","design"}});
    const auto& item=design.at("structuredContent").at("items")[0];
    Check(design.at("structuredContent").at("brushes")==1 && item.at("bounds").at("max")[1]==128 && !item.contains("edges") && item.at("edgeCount")==2,"design bounds instead of edges");
    auto plan=h.Call("plan_render");
    Check(plan.at("isError")==false && plan.at("structuredContent").at("pieces")==1 && plan.at("structuredContent").at("actors")==1,"live plan scene");
}
// map_query's editor measurements: the replies as the editor writes them
// (McpAnalysisModel.h), read back as text, and reachability's start and poll.
void Analyses()
{
    namespace A=Mcp::Analysis;
    Harness h;
    std::vector<LightShadow::Cell> cells;
    for(int i=0;i<20;++i)
    {
        LightShadow::Cell c;c.at={i*64.0+32,32,0};c.band=i<15?LightShadow::Band::Exposed:LightShadow::Band::Hidden;c.value=i<15?150:10;c.baked=c.value;
        cells.push_back(c);
    }
    const std::map<int,std::string> names{{1,"Lobby"}};
    LightShadow::Settings settings;settings.cell=64;
    h.fake.On("lightshadow.scan",A::ScanJson(cells,std::vector<int>(cells.size(),1),names,A::ReadScan({{"maxPatches",2}},settings),false));
    auto stealth=h.Call("map_query",{{"what","stealth"},{"zone","Lobby"},{"limit",2},{"options",{{"thresholds",{{"hiddenBelow",30}}},{"regions",1},{"bogus",1}}}});
    const auto* scan=h.fake.Last("lightshadow.scan");
    Check(stealth.at("isError")==false && scan->args.at("zone")=="Lobby" && scan->args.at("maxPatches")==2 && scan->args.at("thresholds").at("hiddenBelow")==30 &&
          scan->args.at("regions")==1 && !scan->args.contains("bogus"),"stealth's arguments go to lightshadow.scan");
    Check(scan->timeoutMs>=600000,"a big map takes a while to sample");
    Check(Text(stealth).find("20 floor patches over 81,920 square units, 25.0% hidden, 0.0% partly visible, 75.0% exposed")!=std::string::npos,"the bands as the editor measured them");
    Check(Text(stealth).find("Largest exposed region: 15 patches (61,440 square units) around [480, 32, 0] in Lobby")!=std::string::npos,"the largest regions");
    Check(stealth.at("structuredContent").at("samples").size()==2 && stealth.at("structuredContent").at("next")[0].at("args").at("include")[0]=="stealth","samples, then map_validate");

    // Reachability: the first call starts the fill, a later one finds it done.
    A::ReachReport running;running.status="running";running.run=4;running.teams=1;running.nodes={300,0};running.worked={true,false};running.seconds=2;
    auto reply=A::ReachStatusJson(running);reply["started"]=true;
    h.fake.On("reach.run",reply);
    auto first=h.Call("map_query",{{"what","reachability"},{"team","spy"},{"box",{{"min",{0,0,0}},{"max",{100,100,100}}}}});
    Check(first.at("isError")==false && h.fake.Last("reach.run")->args.at("team")=="spy","reachability starts a run for the team asked for");
    Check(Text(first).find("Reachability run 4 is working it out")!=std::string::npos && Text(first).find("spies 300 cells")!=std::string::npos,"how far it has got");
    const auto& again=first.at("structuredContent").at("next")[0];
    Check(again.at("tool")=="map_query" && again.at("args").at("what")=="reachability" && again.at("args").at("team")=="spy" && h.fake.Count("reach.cells")==0,"and to call again");
    A::ReachReport done=running;done.status="done";done.summary.spies=250;done.summary.both=50;
    done.findings={{1,"Spies cannot reach","Term1 is out of the spies' reach on foot.",{"MyLevel.Term1"}}};
    h.fake.Clear("reach.run");
    h.fake.On("reach.run",A::ReachStatusJson(done));
    std::vector<Reach::Patch> patches{{{16,16,0},3},{{48,16,0},1},{{900,900,0},1}};
    h.fake.On("reach.cells",[&](const Json& args,const CallOptions&){return A::ReachCellsJson(patches,32,A::ReadTeams(args),A::ReadBox(args),static_cast<size_t>(args.value("max",2000)));});
    auto second=h.Call("map_query",{{"what","reachability"},{"team","spy"},{"box",{{"min",{0,0,0}},{"max",{100,100,100}}}},{"limit",50}});
    const auto& r=second.at("structuredContent");
    Check(Text(second).find("spies 300 cells (307,200 square units)")!=std::string::npos && Text(second).find("Objectives out of reach: Term1 (spies)")!=std::string::npos,"what spies reach, and what they do not");
    Check(Text(second).find("Ladders")!=std::string::npos && !r.contains("next"),"what is not modelled; nothing to wait for");
    Check(r.at("cellList").at("total")==2 && h.fake.Last("reach.cells")->args.at("max")==50 && h.fake.Last("reach.cells")->args.at("box").at("max")[0]==100,"the cells in the box");

    // Performance: the Render Budget's zones against the guideline.
    RenderBudget::Scene scene;
    scene.zoneNames={{1,"Lobby"},{2,"Vault"}};
    std::vector<std::string> paths;
    for(int i=0;i<6;++i)
    {
        RenderBudget::Item item;item.name="Crate"+std::to_string(i);item.zone=1;item.kind=RenderBudget::Kind::StaticMesh;item.drawn=true;item.triangles=800;item.mesh="Pkg.Crate";
        scene.items.push_back(item);paths.push_back("MyLevel.Crate"+std::to_string(i));
    }
    RenderBudget::Guidelines guide;guide.perZone[RenderBudget::StaticMeshes]=5;
    const auto report=RenderBudget::Analyse(scene,guide);
    h.fake.On("renderbudget.scan",[&](const Json& args,const CallOptions&){return A::BudgetJson(scene,report,paths,A::ReadBudget(args));});
    auto performance=h.Call("map_query",{{"what","performance"},{"limit",500},{"camera",false}});
    const auto* budget=h.fake.Last("renderbudget.scan");
    Check(performance.at("isError")==false && budget->args.at("top")==100 && budget->args.at("camera")==false,"top is at most 100; camera passed through");
    Check(Text(performance).find("1 of 2 zones over the RE+ guideline")!=std::string::npos && Text(performance).find("Lobby (staticMeshes 6 of 5)")!=std::string::npos,"the zones over");
    Check(Text(performance).find("Pkg.Crate (6 x 800 triangles)")!=std::string::npos && performance.at("structuredContent").at("next")[0].at("args").at("include")[0]=="performance","costliest meshes");
    h.fake.Clear("lightshadow.scan");
    h.fake.Fail("lightshadow.scan",Bridge::Code::EditorError,"The map has no BSP. Build its geometry first.");
    auto failed=h.Call("map_query",{{"what","stealth"}});
    Check(failed.at("isError")==true && Text(failed).find("Build its geometry")!=std::string::npos,"the editor's refusal comes back");
}
void Screenshot()
{
    Harness h;
    h.fake.On("view.screenshot",Json{{"png","iVBORw0KGgo="},{"width",640},{"height",480},{"viewport","perspective"}});
    h.fake.On("objective.actors",Json::array({{{"path","MyLevel.PlayerStart0"},{"class","Engine.PlayerStart"},{"kind","Player start"},{"team","0"}},
                                               {{"path","MyLevel.PlayerStart1"},{"class","Engine.PlayerStart"},{"kind","Player start"},{"team","1"}}}));
    auto shot=h.Call("view_screenshot",{{"preset","spawn:spy"},{"maxEdge",640}});
    Check(shot.at("isError")==false && shot.at("content")[1].at("type")=="image" && shot.at("content")[1].at("data")=="iVBORw0KGgo=","image content");
    const auto* call=h.fake.Last("view.screenshot");
    Check(call->args.at("frame").size()==1 && call->args.at("frame")[0].at("path")=="MyLevel.PlayerStart0" && call->args.at("maxEdge")==640,"preset frames the spy starts");
    Check(!shot.at("structuredContent").contains("png"),"no base64 in structured content");
}
// Every GE of the map: ge.scan over a map export with several kinds (the
// editor's own scan, McpGeScanModel.h), Map Design's records laid over it, an
// older editor's ge.list, the live plan and the screenshot overlay.
const char* kGeExport="Begin Map\nBegin Actor Class=LevelInfo Name=LevelInfo0\nEnd Actor\nBegin Surface\nEnd Surface\nBegin GE\n"
    "GE ADD LG X1=-256.000000 Y1=512.000000 Z1=208.000000 X2=256.000000 Y2=512.000000 Z2=208.000000\n"
    "GE ADD LADDER X1=0 Y1=300 Z1=0 X2=0 Y2=300 Z2=320 X3=0 Y3=332 Z3=0\n"
    "GE ADD ZL X1=1000 Y1=0 Z1=600 X2=3000 Y2=0 Z2=300\n"
    "GE ADD PIPE X1=40 Y1=40 Z1=0 X2=40 Y2=40 Z2=512 X3=40 Y3=72 Z3=0\n"
    "GE ADD FENCE X1=0 Y1=-900 Z1=96 X2=256 Y2=-900 Z2=96\n"
    "End GE\nEnd Map\n";
void Ges()
{
    Harness h;
    auto scan=[](const Json& args,const CallOptions&){return GeScan::Scan(kGeExport,args);};
    h.fake.On("ge.scan",scan);
    h.fake.On("ge.list",Json{{"elements",Json::array({
        {{"kind","Ladder"},{"points",{{0,300,0},{0,300,320},{0,332,0}}},{"members",Json::array({{{"path","MyLevel.Brush4"},{"class","Engine.Brush"}}})},{"command","GE ADD LADDER ..."}},
        {{"kind","Pole"},{"points",{{900,900,0},{900,900,400}}},{"members",Json::array()},{"command","GE ADD POLE ..."}}})}});
    auto all=h.Call("map_query",{{"what","ges"}});
    const auto& s=all.at("structuredContent");
    Check(all.at("isError")==false && s.at("source")=="ge.scan" && s.at("total")==5 && s.at("ges").size()==5 && s.at("counts").at("LADDER")==1,"every GE of the export");
    Check(h.fake.Last("ge.scan")->args==Json{{"max",500}},"limit is ge.scan's max");
    Check(s.at("ges")[1].at("design").at("members")[0].at("path")=="MyLevel.Brush4" && !s.at("ges")[0].contains("design"),"Map Design's record on the GE it placed");
    Check(s.at("designRecords").at("missing")[0].at("kind")=="Pole" && Text(all).find("Map Design placed 1 of them (design). 1 Map Design record matches no GE")!=std::string::npos,"a record whose GE is gone");
    Check(Text(all).find("The map has 5 GEs: 1 fence (FENCE), 1 ladder (LADDER), 1 ledge (LG)")!=std::string::npos && Text(all).find("not an ID")!=std::string::npos,"counts by kind, and indexes are no IDs");
    auto some=h.Call("map_query",{{"what","ges"},{"kinds",{"zipline","LG"}},{"box",{{"min",{-1000,-1000,0}},{"max",{4000,1000,1000}}}},{"limit",1}});
    const auto& t=some.at("structuredContent");
    const auto* asked=h.fake.Last("ge.scan");
    Check(asked->args.at("kinds")==Json::array({"zipline","LG"}) && asked->args.at("max")==1 && asked->args.at("box").at("max")[0]==4000,"box, kinds and limit go to ge.scan");
    Check(t.at("matched")==2 && t.at("returned")==1 && t.at("truncated")==true && !t.at("designRecords").contains("missing") && Text(some).find("Showing the first 1")!=std::string::npos,
          "a filtered, capped read calls no record missing");
    // An editor without ge.scan: Map Design's records only, and it says so.
    h.fake.Clear("ge.scan");
    auto old=h.Call("map_query",{{"what","ges"},{"kinds",{"pole"}}});
    Check(old.at("isError")==false && old.at("structuredContent").at("source")=="ge.list" && old.at("structuredContent").at("partial")==true && old.at("structuredContent").at("total")==2 &&
          old.at("structuredContent").at("ges").size()==1 && old.at("structuredContent").at("ges")[0].at("kind")=="POLE" && Text(old).find("no ge.scan")!=std::string::npos,"ge.list in its place");
    h.fake.On("ge.scan",scan);
    // The live plan draws them all.
    h.fake.On("design.scene",Json::array({{{"path","MyLevel.Brush3"},{"class","Engine.Brush"},{"csg",2},{"edges",{{{-512,-1024,0},{512,1024,512}}}}}}));
    auto plan=h.Call("plan_render");
    Check(plan.at("isError")==false && plan.at("structuredContent").at("ges").at("drawn")==5 && Text(plan).find("1 piece, 0 actors, 5 GEs")!=std::string::npos,"plan_render draws every GE");
    // The screenshot, with every GE the camera saw drawn on it: a top view
    // four units a pixel, centred on (0, 300).
    Image::Rgba dark(320,240,{10,10,10,255});
    const Json camera{{"location",{0,300,4000}},{"rotation",{-16384,0,0}},{"mode",13},{"FovAngle",90},{"OrthoZoom",19200}};
    h.fake.On("view.screenshot",Json{{"png",Bridge::Base64(Image::EncodePng(dark))},{"mimeType","image/png"},{"width",320},{"height",240},{"viewport","top"},{"camera",camera}});
    auto drawn=h.Call("view_screenshot",{{"viewport","top"},{"overlay",{"ges"}}});
    const auto& o=drawn.at("structuredContent");
    Check(drawn.at("isError")==false && o.at("overlay").at("drawn")==3 && o.at("overlay").at("offscreen")==2 && o.at("overlay").at("total")==5 && o.at("camera")==camera,
          "three GEs in view, two outside, and the camera in the result");
    Check(h.fake.Last("ge.scan")->args.at("max")==5000 && Text(drawn).find("with 3 GEs of the map's 5 drawn")!=std::string::npos,"every GE is read; the text says how many were drawn");
    const auto picture=Image::DecodePng(Bridge::Unbase64(drawn.at("content")[1].at("data").get<std::string>()));
    const auto* ledge=picture.At(130,173);
    Check(picture.width==320 && ledge[0]>200 && ledge[1]>150 && ledge[2]<80 && picture.At(5,5)[0]==10,"the ledge in its colour, the rest as shot");
    Check(h.Call("view_screenshot",{{"overlay",{"lights"}}}).at("isError")==true,"ges is the only overlay");
    // An editor that reports no camera: the picture as shot, and why.
    h.fake.Clear("view.screenshot");
    h.fake.On("view.screenshot",Json{{"png","iVBORw0KGgo="},{"width",640},{"height",480},{"viewport","perspective"}});
    auto plain=h.Call("view_screenshot",{{"overlay",{"ges"}}});
    Check(plain.at("isError")==false && plain.at("content")[1].at("data")=="iVBORw0KGgo=" && plain.at("structuredContent").at("overlayError").get<std::string>().find("camera")!=std::string::npos,
          "no camera, no overlay, the shot still comes back");
}
void Mutations()
{
    Harness h;
    h.fake.On("editor.state",OpenState());
    h.Result("resources/subscribe",{{"uri","scct://editor/state"}});
    h.Result("resources/subscribe",{{"uri","scct://rules"}});
    // A long build's heartbeats (BridgeClient while the editor sends nothing) are progress too.
    h.fake.Progress("design.build",Json::array({{{"t","progress"},{"stage","building"}},BridgeClient::Heartbeat(3,15),BridgeClient::Heartbeat(3,150)}));
    h.fake.On("design.build",Json(true));
    h.fake.On("mapcheck.run",Json{{"rows",Json::array({{{"severity","warning"},{"message","Brush is not closed"}},{{"severity","error"},{"message","No PlayerStart"}}})},{"summary","1 error"}});
    h.Clear();
    auto built=h.Call("map_build",Json::object(),{{"progressToken","p1"}});
    Check(built.at("isError")==false && Text(built).find("Map Check: 1 error, 1 warning")!=std::string::npos,"build then Map Check");
    Check(built.at("structuredContent").at("mapcheck").at("rows")[0].at("severity")=="error","errors first");
    auto progress=h.Notes("notifications/progress");
    Check(progress.size()>=2 && progress[0].at("params").at("progressToken")=="p1","progress notifications carry the token");
    for(size_t i=1;i<progress.size();++i)Check(progress[i].at("params").at("progress").get<double>()>progress[i-1].at("params").at("progress").get<double>(),"progress rises");
    Check(std::any_of(progress.begin(),progress.end(),[](const Json& p){return p.at("params").value("message",std::string())=="design.build: still running, 2 min in";}),
          "a heartbeat says how long it has run");
    auto updates=h.Notes("notifications/resources/updated");
    Check(updates.size()==1 && updates[0].at("params").at("uri")=="scct://editor/state","subscribers of live resources hear about changes");
    h.Clear();
    h.Call("map_build",{{"dryRun",true}});
    Check(h.Notes("notifications/resources/updated").empty(),"a dry run changes nothing");
    Check(h.fake.Last("design.build")->dryRun,"dryRun reaches the bridge");
    h.server->OnBridgeEvent({{"t","event"},{"kind","map_changed"}});
    Check(h.Notes("notifications/resources/updated").size()==1,"bridge events notify too");
    h.Result("resources/unsubscribe",{{"uri","scct://editor/state"}});
    h.Clear();
    h.server->OnBridgeEvent({{"t","event"},{"kind","map_changed"}});
    Check(h.Notes("notifications/resources/updated").empty(),"unsubscribed");

    // Undo: the bridge's undo record comes back in the result and is editor_undo's default.
    auto result=h.Call("map_file",{{"action","save_as"},{"mapName","AQUARIUM"}});
    Check(result.at("isError")==true || h.fake.Count("map.save")==0,"no script for map.save yet");
    h.fake.On("map.save",Json{{"file","C:/Game/Packages/MapsEd/AquaD.sdc"},{"saved",true}});
    result=h.Call("map_file",{{"action","save_as"},{"mapName","AQUARIUM"}});
    Check(result.at("isError")==false && h.fake.Last("map.save")->args.at("path")=="AquaD.sdc","the wiki's four letters plus D");
    Check(result.at("structuredContent").at("next")[0].at("tool")=="editor_restart","a first save suggests the restart Map Settings needs");
    const auto saves=h.fake.Count("map.save");
    auto badName=h.Call("map_file",{{"action","save_as"},{"path","Aqua D"}});
    Check(badName.at("isError")==true && h.fake.Count("map.save")==saves,"names with spaces refused before the bridge");
    auto dirty=OpenState();dirty["dirty"]=true;
    h.fake.Clear("editor.state");h.fake.On("editor.state",dirty);
    auto refused=h.Call("map_file",{{"action","new"}});
    Check(refused.at("isError")==true && Text(refused).find("unsaved changes")!=std::string::npos && h.fake.Count("map.new")==0,"unsaved changes are not discarded unless asked");
    h.fake.On("map.new",OpenState());
    Check(h.Call("map_file",{{"action","new"},{"discardUnsaved",true}}).at("isError")==false && h.fake.Last("map.new")->args.at("discard")==true,"discard when asked");

    h.fake.On("authoring.preview",Json{{"rows",Json::array({{{"change","Add"},{"target","Lamp"}}})},{"tally","1 added"}});
    Json document{{"format","scct.map-changes"},{"version",2},{"map","*"},{"operations",Json::array({{{"op","create"},{"id","Lamp"},{"class","Engine.Light"},{"properties",{{"Location",{{"X","0"},{"Y","0"},{"Z","64"}}}}}}})}};
    auto preview=h.Call("map_changes_apply",{{"document",document},{"dryRun",true}});
    Check(preview.at("isError")==false && h.fake.Count("authoring.apply")==0 && Text(preview).find("1 added")!=std::string::npos,"dry run previews");
    h.fake.On("authoring.apply",Json{{"identities",{{"Lamp",{{"path","MyLevel.Light5"},{"class","Engine.Light"}}}}},{"deleted",Json::array()}});
    auto applied=h.Call("map_changes_apply",{{"document",document},{"label","Add a lamp"}});
    const auto& r=applied.at("structuredContent");
    Check(applied.at("isError")==false && r.at("created")[0].at("identity").at("path")=="MyLevel.Light5","created identities");
    Check(r.at("undo").at("call").get<unsigned>()>0 && h.fake.Last("authoring.apply")->label=="Add a lamp","undo block and label");
    const auto call=r.at("undo").at("call").get<unsigned>();
    h.fake.On("undo.call",Json{{"steps",1}});
    auto undone=h.Call("editor_undo");
    Check(undone.at("isError")==false && h.fake.Last("undo.call")->args.at("call")==call,"editor_undo undoes the last MCP call");
    Check(h.Call("map_changes_apply",{{"document",{{"format","scct.level-spec"}}}}).at("isError")==true,"a spec is not a change file");
}
void ActorsEdit()
{
    Harness h;
    h.fake.On("actors.query",Json{{"actors",Json::array({{{"path","MyLevel.Light1"},{"class","Engine.Light"},{"name","Light1"}},
                                                          {{"path","MyLevel.Door2"},{"class","Engine.Mover"},{"name","Door2"}}})},{"total",2}});
    h.fake.On("magic.inspect",[](const Json& a,const CallOptions&){return Json{{"actor",a.at("actor")},{"values",{{"Tag","\""+a.at("actor").at("path").get<std::string>()+"\""}}}};});
    h.fake.On("authoring.mapid",Json{{"map","c:\\game\\packages\\mapsed\\aquad.sdc"}});
    h.fake.On("mcp.plan",Json{{"steps",{{"e1",{{"deleted",Json::array()}}},{"e2",{{"moved",1}}}}},{"undo",{{"steps",1}}}});
    auto refused=h.Call("actors_edit",{{"edits",Json::array({{{"action","delete"},{"actor","MyLevel.Door2"}}})}});
    Check(refused.at("isError")==true && Text(refused).find("allowDeletes")!=std::string::npos && h.fake.Count("mcp.plan")==0,"deletes need allowDeletes");
    auto edited=h.Call("actors_edit",{{"allowDeletes",true},{"label","Tidy"},{"edits",Json::array({
        {{"action","set"},{"actor","Light1"},{"properties",{{"LightBrightness","96"}}}},
        {{"action","move"},{"actor","MyLevel.Light1"},{"delta",{0,0,64}}},
        {{"action","delete"},{"actor","Door2"}},
        {{"action","set"},{"actor","Light1"},{"properties",{{"LightHue","20"}}}}})}});
    Check(edited.at("isError")==false,"edit runs");
    const auto plan=h.fake.Last("mcp.plan")->args;
    Check(plan.at("label")=="Tidy" && plan.at("steps").size()==2,"one plan: the document, then the moves");
    const auto& doc=plan.at("steps")[0].at("args").at("document");
    Check(plan.at("steps")[0].at("op")=="authoring.apply" && doc.at("version")==3 && doc.at("allowDeletes")==true && doc.at("map")=="c:\\game\\packages\\mapsed\\aquad.sdc","v3 document with the exported map id");
    Check(doc.at("operations")[0].at("op")=="delete" && doc.at("operations")[0].at("before").at("Tag")=="\"MyLevel.Door2\"","delete first, with its before");
    Check(doc.at("operations")[1].at("op")=="update" && doc.at("operations")[1].at("properties").size()==2,"sets on one actor merged into one update");
    Check(plan.at("steps")[1].at("op")=="placement.move" && plan.at("steps")[1].at("args").at("moves")[0].at("delta")[2]==64,"move step");
    Check(edited.at("structuredContent").at("undo").at("steps")==1,"undo block");
    Check(Text(h.Call("actors_edit",{{"edits",Json::array({{{"action","explode"},{"actor","Light1"}}})}})).find("edits[0].action must be one of set")!=std::string::npos,"unknown action explained");
}
// actors_edit's scale (DrawScale or DrawScale3D through the Map JSON update)
// and replace_mesh (the editor's replace on the usage rows of the mesh each
// actor draws, or of every placed copy), in one plan.
void MeshEdits()
{
    Harness h;
    const Json three={{"path","MyLevel.StaticMeshActor3"},{"class","Engine.StaticMeshActor"}},four={{"path","MyLevel.StaticMeshActor4"},{"class","Engine.StaticMeshActor"}};
    h.fake.On("actors.query",[&](const Json& a,const CallOptions&)
    {
        Json actors=Json::array({three,four});
        actors[0]["name"]="StaticMeshActor3";actors[1]["name"]="StaticMeshActor4";
        // replace_mesh reads what the actors draw.
        if(a.contains("fields")){actors[0]["values"]={{"StaticMesh","StaticMesh'Generic_Ind.Caisses.Caisse01'"}};actors[1]["values"]={{"StaticMesh","None"}};}
        return Json{{"actors",actors},{"total",2}};
    });
    h.fake.On("magic.inspect",[](const Json& a,const CallOptions&){return Json{{"actor",a.at("actor")},{"values",{{"DrawScale","1.000000"}}}};});
    h.fake.On("authoring.mapid",Json{{"map","c:\\game\\packages\\mapsed\\aquad.sdc"}});
    auto row=[](const Json& actor,const char* property,bool replaceable,int surface=-1)
    {return Json{{"actor",actor},{"property",property},{"direct",replaceable},{"replaceable",replaceable},{"selected",false},{"surface",surface}};};
    const Json five={{"path","MyLevel.StaticMeshActor5"},{"class","Engine.StaticMeshActor"}},six={{"path","MyLevel.Mover6"},{"class","Engine.Mover"}};
    h.fake.On("usages",Json::array({row(three,"StaticMesh",true),row(five,"StaticMesh",true),row(three,"Skins[0]",true),row(Json(),"BSP surface 4",true,4),row(six,"StaticMesh",false)}));
    h.fake.On("mcp.plan",Json{{"steps",Json::object()},{"undo",{{"steps",1}}}});
    auto edited=h.Call("actors_edit",{{"label","Swap crate"},{"edits",Json::array({
        {{"action","scale"},{"actor","StaticMeshActor3"},{"scale",1.5}},
        {{"action","scale"},{"actor","StaticMeshActor4"},{"scale",{1,2.25,0.5}}},
        {{"action","replace_mesh"},{"actor","StaticMeshActor3"},{"to","StaticMesh'AquaD_STM.Caisse01_Edit'"}}})}});
    Check(edited.at("isError")==false,("scale and replace_mesh run: "+Text(edited)).c_str());
    auto plan=h.fake.Last("mcp.plan")->args;
    Check(plan.at("steps").size()==2 && plan.at("steps")[0].at("op")=="authoring.apply" && plan.at("steps")[1].at("op")=="replace","one plan: the document, then the replace");
    const auto& ops=plan.at("steps")[0].at("args").at("document").at("operations");
    Check(ops.size()==2 && ops[0].at("properties")==Json({{"DrawScale","1.5"}}) && ops[0].at("before").at("DrawScale")=="1.000000","one number is DrawScale, checked against its value");
    Check(ops[1].at("properties")==Json({{"DrawScale3D",{{"X","1"},{"Y","2.25"},{"Z","0.5"}}}}),"three are DrawScale3D");
    const auto& swap=plan.at("steps")[1].at("args");
    Check(swap.at("source")=="Generic_Ind.Caisses.Caisse01" && swap.at("replacement")=="AquaD_STM.Caisse01_Edit","from the mesh the actor draws to the new one");
    Check(swap.at("usages")==Json::array({row(three,"StaticMesh",true)}),"only that actor's StaticMesh row: not its Skins, a surface or another actor");
    Check(h.fake.Last("usages")->args.at("asset")=="Generic_Ind.Caisses.Caisse01" && h.fake.Last("actors.query")->args.at("fields")==Json::array({"StaticMesh"}),"the mesh read, then its usages");
    // Every placed copy of a mesh.
    edited=h.Call("actors_edit",{{"edits",Json::array({{{"action","replace_mesh"},{"from","Generic_Ind.Caisses.Caisse01"},{"to","AquaD_STM.Caisse01_Edit"}}})}});
    Check(edited.at("isError")==false,("every copy: "+Text(edited)).c_str());
    plan=h.fake.Last("mcp.plan")->args;
    Check(plan.at("steps").size()==1 && plan.at("steps")[0].at("args").at("usages")==Json::array({row(three,"StaticMesh",true),row(five,"StaticMesh",true)}),"every replaceable StaticMesh row");
    Check(edited.at("structuredContent").at("changed")==Json::array({"MyLevel.StaticMeshActor3","MyLevel.StaticMeshActor5"}),"the actors it changes");
    // Refusals, before anything runs.
    const auto plans=h.fake.Count("mcp.plan");
    auto refused=[&](const Json& edit,const std::string& expected)
    {
        const auto r=h.Call("actors_edit",{{"edits",Json::array({edit})}});
        Check(r.at("isError")==true && Text(r).find(expected)!=std::string::npos && h.fake.Count("mcp.plan")==plans,("refused ("+expected+"): "+Text(r)).c_str());
    };
    refused({{"action","replace_mesh"},{"actor","StaticMeshActor4"},{"to","AquaD_STM.X"}},"draws no static mesh");
    refused({{"action","replace_mesh"},{"actor","StaticMeshActor4"},{"from","Generic_Ind.Caisses.Caisse01"},{"to","AquaD_STM.X"}},"does not draw");
    refused({{"action","replace_mesh"},{"actor","StaticMeshActor3"},{"to","Caisse01"}},"full path");
    refused({{"action","replace_mesh"},{"actor","StaticMeshActor3"}},"needs to");
    refused({{"action","replace_mesh"},{"from","A.B"},{"to","a.b"}},"both");
    refused({{"action","replace_mesh"},{"to","A.B"}},"Every edit needs actor");
    refused({{"action","scale"},{"actor","StaticMeshActor3"},{"scale",0}},"positive");
    refused({{"action","scale"},{"actor","StaticMeshActor3"},{"scale",{1,2}}},"DrawScale3D");
    refused({{"action","drop"},{"actor","StaticMeshActor3"},{"surface",7}},"at most 6");
    h.fake.Clear("usages");
    h.fake.On("usages",Json::array({row(six,"StaticMesh",false)}));
    refused({{"action","replace_mesh"},{"from","Generic_Ind.Caisses.Caisse01"},{"to","AquaD_STM.X"}},"No placed actor draws");
    // A copy the same call deletes is left out of every copy's swap, and an
    // actor named for both is refused before anything runs.
    h.fake.Clear("usages");
    h.fake.On("usages",Json::array({row(three,"StaticMesh",true),row(five,"StaticMesh",true)}));
    auto both=h.Call("actors_edit",{{"allowDeletes",true},{"edits",Json::array({{{"action","delete"},{"actor","StaticMeshActor3"}},
        {{"action","replace_mesh"},{"from","Generic_Ind.Caisses.Caisse01"},{"to","AquaD_STM.Caisse01_Edit"}}})}});
    Check(both.at("isError")==false,("delete and every copy: "+Text(both)).c_str());
    plan=h.fake.Last("mcp.plan")->args;
    Check(plan.at("steps").size()==2 && plan.at("steps")[1].at("op")=="replace" && plan.at("steps")[1].at("args").at("usages")==Json::array({row(five,"StaticMesh",true)}),
          "the deleted copy is not swapped");
    const auto before=h.fake.Count("mcp.plan");
    auto named=h.Call("actors_edit",{{"allowDeletes",true},{"edits",Json::array({{{"action","delete"},{"actor","StaticMeshActor3"}},
        {{"action","replace_mesh"},{"actor","StaticMeshActor3"},{"from","Generic_Ind.Caisses.Caisse01"},{"to","AquaD_STM.X"}}})}});
    Check(named.at("isError")==true && Text(named).find("both deleted and edited")!=std::string::npos && h.fake.Count("mcp.plan")==before,"deleted and replaced: refused");
}
// A brush vertex by vertex: map_query what:"brush" reads brush.polygons, and
// actors_edit move_vertices is a brush.setvertices step of its plan, its
// vertices checked here before the editor sees them, with dryRun.
void BrushVertices()
{
    Harness h;
    const Json ramp{{"path","MyLevel.Ramp3"},{"class","Engine.Brush"}};
    h.fake.On("brush.polygons",Json{{"brush",ramp},{"csg","add"},{"csgOper",1},{"location",{512,0,0}},{"rotation",{0,0,0}},{"space","local"},{"locked",false},
                                    {"closed",true},{"convex",true},{"polygonCount",5},{"vertexCount",18},{"fingerprint","00112233aabbccdd"},{"polygons",Json::array()}});
    auto read=h.Call("map_query",{{"what","brush"},{"name","Ramp3"},{"space","local"},{"limit",10}});
    const auto* polygons=h.fake.Last("brush.polygons");
    Check(read.at("isError")==false && polygons->args.at("brush")=="Ramp3" && polygons->args.at("space")=="local" && polygons->args.at("max")==10,
          "map_query brush passes name, space and limit (as max) to brush.polygons");
    Check(Text(read).find("MyLevel.Ramp3 (add, closed, convex): 5 polygons, 18 vertices in local space")!=std::string::npos && Text(read).find("move_vertices")!=std::string::npos,
          "the summary says its shape and how to edit it");
    Check(read.at("structuredContent").at("fingerprint")=="00112233aabbccdd","the result is brush.polygons'");
    h.Call("map_query",{{"what","brush"},{"actor",ramp}});
    Check(h.fake.Last("brush.polygons")->args.at("brush")==ramp && h.fake.Last("brush.polygons")->args.at("space")=="world" && !h.fake.Last("brush.polygons")->args.contains("max"),
          "or actor, world space by default");
    Check(h.Call("map_query",{{"what","brush"}}).at("isError")==true,"a brush needs a name");
    h.fake.Clear("brush.polygons");
    h.fake.Fail("brush.polygons",Bridge::Code::Refused,"MyLevel.Light1 (Engine.Light) is not a brush: only brushes have polygons.","not_brush");
    auto light=h.Call("map_query",{{"what","brush"},{"name","Light1"}});
    Check(light.at("isError")==true && Text(light).find("not_brush")!=std::string::npos,"the editor's refusal comes back with its reason");

    h.fake.On("actors.query",Json{{"actors",Json::array({{{"path","MyLevel.Ramp3"},{"class","Engine.Brush"},{"name","Ramp3"}}})},{"total",1}});
    h.fake.On("mcp.plan",[](const Json& args,const CallOptions& options)
    {
        if(options.dryRun)
            return Json{{"preview",Json::array({{{"step","e1"},{"section","steps"},{"change","brush.setvertices"},{"target","MyLevel.Ramp3"},
                                                 {"note","Moves 6 vertices of 4 polygons of MyLevel.Ramp3."},{"preview",{{"dryRun",true},{"moved",6}}}}})},
                        {"plan",args},{"dryRun",true},{"ok",true}};
        return Json{{"steps",{{"e1",{{"brush",{{"path","MyLevel.Ramp3"},{"class","Engine.Brush"}}},{"moved",6},{"polygons",{0,2,3,4}},{"rebuild",true}}}}},{"undo",{{"steps",1}}}};
    });
    // Raise the ramp's high edge by 64 (scct://docs/tool-reference's example).
    const Json vertices=Json::array({{{"from",{1024,0,128}},{"to",{1024,0,192}}},{{"from",{1024,256,128}},{"to",{1024,256,192}}}});
    auto dry=h.Call("actors_edit",{{"dryRun",true},{"edits",Json::array({{{"action","move_vertices"},{"actor","Ramp3"},{"vertices",vertices},{"before","00112233aabbccdd"}}})}});
    const auto* plan=h.fake.Last("mcp.plan");
    Check(dry.at("isError")==false && plan->dryRun && plan->args.at("dryRun")==true && plan->args.at("steps").size()==1,"a dry run is the plan's, which changes nothing");
    const auto& step=plan->args.at("steps")[0];
    Check(step.at("op")=="brush.setvertices" && step.at("args").at("brush")==ramp && step.at("args").at("edits")==vertices && step.at("args").at("space")=="world" &&
          step.at("args").at("before")=="00112233aabbccdd","one brush.setvertices step: the resolved brush, the vertices as edits, world space, before");
    Check(dry.at("structuredContent").at("preview")[0].at("change")=="brush.setvertices" && dry.at("structuredContent").at("undo").is_null(),"its preview row and no undo block");
    auto applied=h.Call("actors_edit",{{"label","Raise the ramp"},{"edits",Json::array({{{"action","move_vertices"},{"actor","MyLevel.Ramp3"},{"vertices",vertices},{"space","local"}}})}});
    const auto& r=applied.at("structuredContent");
    Check(applied.at("isError")==false && h.fake.Last("mcp.plan")->args.at("steps")[0].at("args").at("space")=="local" && !h.fake.Last("mcp.plan")->args.at("steps")[0].at("args").contains("before"),
          "space as given, no before unless given");
    Check(r.at("undo").at("steps")==1 && r.at("changed")[0]=="MyLevel.Ramp3" && r.at("steps").at("e1").at("moved")==6,"one Undo step");
    Check(r.at("next")[0].at("tool")=="map_build" && r.at("next")[0].at("args").at("what")=="geometry","a geometry rebuild comes next");
    Check(r.at("warnings").dump().find("surface indices change")!=std::string::npos,"and BSP surface indices change with it");
    // Vertices the editor would refuse to read never reach it.
    const auto plans=h.fake.Count("mcp.plan");
    auto bad=h.Call("actors_edit",{{"edits",Json::array({{{"action","move_vertices"},{"actor","Ramp3"},{"vertices",Json::array({{{"from",{0,0,0}}}})}}})}});
    Check(bad.at("isError")==true && Text(bad).find("vertices[0] needs to")!=std::string::npos && Text(bad).find("MyLevel.Ramp3")!=std::string::npos && h.fake.Count("mcp.plan")==plans,
          "a vertex with nowhere to go is refused before the editor");
    auto none=h.Call("actors_edit",{{"edits",Json::array({{{"action","move_vertices"},{"actor","Ramp3"}}})}});
    Check(none.at("isError")==true && Text(none).find("vertices is a list")!=std::string::npos && h.fake.Count("mcp.plan")==plans,"so is a move with no vertices");
    auto space=h.Call("actors_edit",{{"edits",Json::array({{{"action","move_vertices"},{"actor","Ramp3"},{"vertices",vertices},{"space","up"}}})}});
    Check(space.at("isError")==true && h.fake.Count("mcp.plan")==plans,"space is world or local");
    // The editor's refusal (a polygon that would bend) comes back with its reason.
    h.fake.Clear("mcp.plan");
    h.fake.Fail("mcp.plan",Bridge::Code::Refused,"Plan step \"e1\" (brush.setvertices) failed: Polygon 4 would not be planar.","non_planar",
                Json{{"failedStep","e1"},{"rolledBack",true},{"cause",{{"polygon",4},{"vertex",0},{"distance",15.409}}}});
    auto bent=h.Call("actors_edit",{{"edits",Json::array({{{"action","move_vertices"},{"actor","Ramp3"},{"vertices",Json::array({{{"from",{1024,0,128}},{"to",{1024,0,192}}}})}}})}});
    Check(bent.at("isError")==true && bent.at("structuredContent").at("reason")=="non_planar" && bent.at("structuredContent").at("details").at("cause").at("polygon")==4,
          "refused non_planar, naming the polygon");
    // Two edits of one brush are one step, so the second does not find the
    // brush the first moved; they run before any set of the same call.
    h.fake.Clear("mcp.plan");
    h.fake.On("mcp.plan",Json{{"steps",Json::object()},{"undo",{{"steps",1}}}});
    h.fake.On("magic.inspect",Json{{"actor",ramp},{"values",{{"Location","(X=512,Y=0,Z=0)"}}}});
    h.fake.On("authoring.mapid",Json{{"map","c:\\game\\packages\\mapsed\\aquad.sdc"}});
    const Json first=Json::array({{{"from",{1024,0,128}},{"to",{1024,0,192}}}}),second=Json::array({{{"from",{1024,256,128}},{"to",{1024,256,192}}}});
    auto twice=h.Call("actors_edit",{{"edits",Json::array({{{"action","set"},{"actor","Ramp3"},{"properties",{{"Location","(X=600,Y=0,Z=0)"}}}},
        {{"action","move_vertices"},{"actor","Ramp3"},{"vertices",first},{"before","00112233aabbccdd"}},
        {{"action","move_vertices"},{"actor","MyLevel.Ramp3"},{"vertices",second}}})}});
    Check(twice.at("isError")==false,("two vertex edits of one brush: "+Text(twice)).c_str());
    const auto& steps=h.fake.Last("mcp.plan")->args.at("steps");
    Check(steps.size()==2 && steps[0].at("op")=="brush.setvertices" && steps[1].at("op")=="authoring.apply","one brush.setvertices, before the document's set");
    Check(steps[0].at("args").at("edits")==Json::array({first[0],second[0]}) && steps[0].at("args").at("before")=="00112233aabbccdd","both edits, the one before");
    const auto count=h.fake.Count("mcp.plan");
    auto mixed=h.Call("actors_edit",{{"edits",Json::array({{{"action","move_vertices"},{"actor","Ramp3"},{"vertices",first}},
        {{"action","move_vertices"},{"actor","Ramp3"},{"vertices",second},{"space","local"}}})}});
    Check(mixed.at("isError")==true && Text(mixed).find("world and local")!=std::string::npos && h.fake.Count("mcp.plan")==count,"one space per brush");
    auto gone=h.Call("actors_edit",{{"allowDeletes",true},{"edits",Json::array({{{"action","delete"},{"actor","Ramp3"}},{{"action","move_vertices"},{"actor","Ramp3"},{"vertices",first}}})}});
    Check(gone.at("isError")==true && Text(gone).find("both deleted and edited")!=std::string::npos && h.fake.Count("mcp.plan")==count,"a brush deleted is not reshaped");
}
void Escape()
{
    Harness h;
    Check(Text(h.Call("workflow_request",{{"op","light.set"}})).find("not available over MCP")!=std::string::npos,"blocked ops refused");
    Check(Text(h.Call("workflow_request",{{"op","exec"}})).find("editor_exec")!=std::string::npos,"raw ops go through editor_exec");
    Check(Text(h.Call("workflow_request",{{"op","no.such"}})).find("no op")!=std::string::npos,"unknown op");
    h.fake.On("security.actors",Json::array());
    auto read=h.Call("workflow_request",{{"op","security.actors"}});
    Check(read.at("isError")==false && read.at("structuredContent").at("result").is_array(),"reads pass through");
    // A misordered plan never reaches the editor.
    Json plan{{"steps",Json::array({{{"op","placement.copy"},{"args",{{"members",Json::array()},{"copies",Json::array()}}}},
                                    {{"op","security.delete"},{"args",{{"actor",{{"path","a"},{"class","b"}}}}}}})}};
    auto misordered=h.Call("workflow_request",{{"op","mcp.plan"},{"args",plan}});
    Check(misordered.at("isError")==true && Text(misordered).find("deletes or replaces actors after")!=std::string::npos && h.fake.Count("mcp.plan")==0,"plans checked locally");
    h.fake.Fail("exec",Bridge::Code::Refused,"Raw editor commands are off.","raw_exec_off");
    auto exec=h.Call("editor_exec",{{"command","STAT FPS"}});
    Check(exec.at("isError")==true && Text(exec).find("AllowRawExec=1")!=std::string::npos,"raw exec off explained");
}
void Resources()
{
    Harness h;
    auto rules=h.Result("resources/read",{{"uri","scct://rules"}});
    Check(rules.at("contents")[0].at("mimeType")=="text/markdown" && !rules.at("contents")[0].at("text").get<std::string>().empty(),"rules");
    h.fake.On("editor.state",OpenState());
    auto state=h.Result("resources/read",{{"uri","scct://editor/state"}});
    Check(Json::parse(state.at("contents")[0].at("text").get<std::string>()).at("revision")==11,"live state");
    h.fake.On("view.screenshot",Json{{"png","AAAA"},{"width",4},{"height",4}});
    auto shot=h.Result("resources/read",{{"uri","scct://map/screenshot/latest"}});
    Check(shot.at("contents")[0].at("blob")=="AAAA" && shot.at("contents")[0].at("mimeType")=="image/png","screenshot blob");
    h.fake.On("mcp.sidecar.get",Json{{"sidecar",nullptr}});
    Check(h.Result("resources/read",{{"uri","scct://map/spec"}}).at("contents")[0].at("text")=="null","no spec yet");
    h.fake.On("mapcheck.run",Json{{"rows",Json::array()}});
    Check(h.Request("resources/read",{{"uri","scct://map/validation"}}).contains("result"),"validation falls back to Map Check without map_validate");
    h.fake.connected=false;
    auto offline=h.Request("resources/read",{{"uri","scct://map/summary"}});
    Check(offline.at("error").at("code")==-32603 && offline.at("error").at("message").get<std::string>().find("editor_launch")!=std::string::npos,"live reads explain a missing editor");
    Check(h.Request("resources/read",{{"uri","scct://wiki/no-such-page"}}).at("error").at("code")==-32002,"template miss is not found");
    // A #fragment names a section of a document (the tool descriptions point
    // at scct://docs/tool-reference#<tool>): the whole resource is read.
    h.fake.connected=true;
    const auto whole=h.Result("resources/read",{{"uri","scct://docs/tool-reference"}});
    const auto section=h.Result("resources/read",{{"uri","scct://docs/tool-reference#mechanisms"}});
    Check(section.at("contents")[0].at("text")==whole.at("contents")[0].at("text") && section.at("contents")[0].at("uri")=="scct://docs/tool-reference","a #fragment reads the whole document");
    Check(Json::parse(h.Result("resources/read",{{"uri","scct://editor/state#revision"}}).at("contents")[0].at("text").get<std::string>()).at("revision")==11,"live resources take a fragment too");
    const auto missing=h.Request("resources/read",{{"uri","scct://docs/no-such#x"}});
    Check(missing.at("error").at("code")==-32002 && missing.at("error").at("data").at("uri")=="scct://docs/no-such#x","a missing resource is not found, under the URI asked for");
    h.Result("resources/subscribe",{{"uri","scct://editor/state#anything"}});
    h.Clear();
    h.server->OnBridgeEvent({{"t","event"},{"kind","map_changed"}});
    const auto notes=h.Notes("notifications/resources/updated");
    Check(notes.size()==1 && notes[0].at("params").at("uri")=="scct://editor/state","a subscription with a fragment is to the whole resource");
}
void Approval()
{
    Harness h;
    h.fake.On("approval.status",Json{{"ticket","t5-1"},{"status","pending"}});
    h.fake.On("approval.status",Json{{"ticket","t5-1"},{"status","done"},{"outcome",{{"ok",true},{"result",{{"x",1}}},{"undo",{{"call",12},{"steps",1}}}}}});
    auto approved=h.Call("approval_wait",{{"ticket","t5-1"},{"timeoutSeconds",10}},{{"progressToken","a"}});
    Check(approved.at("isError")==false && approved.at("structuredContent").at("result").at("x")==1 && approved.at("structuredContent").at("undo").at("call")==12,"approved result and its undo");
    Check(h.fake.Count("approval.status")==2 && h.fake.Last("approval.status")->args.at("ticket")=="t5-1","polled until done");
    Check(!h.Notes("notifications/progress").empty(),"waiting reports progress");
    h.fake.On("undo.call",Json{{"steps",1}});
    h.fake.On("editor.state",OpenState());
    h.Call("editor_undo");
    Check(h.fake.Last("undo.call")->args.at("call")==12,"the approved call is what editor_undo reverts");
    h.fake.Clear("approval.status");
    h.fake.On("approval.status",Json{{"ticket","t6-2"},{"status","denied"}});
    auto denied=h.Call("approval_wait",{{"ticket","t6-2"}});
    Check(denied.at("isError")==true && denied.at("structuredContent").at("code")=="denied" && Text(denied).find("declined")!=std::string::npos,"a declined change is an error with advice");
    h.fake.Clear("approval.status");
    h.fake.On("approval.status",Json{{"pending",true}});
    auto waiting=h.Call("approval_wait",{{"ticket","t7"},{"timeoutSeconds",1}});
    Check(waiting.at("isError")==false && waiting.at("structuredContent").at("pending")==true,"still pending after the wait");
}
Json Message(const Json& id,const std::string& method,const Json& params)
{
    Json m{{"jsonrpc","2.0"},{"method",method},{"params",params}};
    if(!id.is_null())m["id"]=id;
    return m;
}
void Cancellation()
{
    Harness h;
    h.Send(Message(99,"tools/call",{{"name","test_block"},{"arguments",Json::object()},{"_meta",{{"progressToken",7}}}}));
    while(!h.gate.started)std::this_thread::sleep_for(std::chrono::milliseconds(1));
    h.Send(Message(100,"tools/call",{{"name","editor_log"},{"arguments",Json::object()}}));
    h.Send(Message(101,"ping",Json::object()));
    Check(h.Find(101).contains("result"),"ping is answered while a tool runs");
    h.Send(Message(nullptr,"notifications/cancelled",{{"requestId",100},{"reason","changed my mind"}}));
    Check(h.cancels==0,"a queued request is dropped without touching the bridge");
    h.Send(Message(nullptr,"notifications/cancelled",{{"requestId",99}}));
    h.server->Wait();
    Check(h.cancels==1,"the running request asks the bridge to stop");
    Check(h.Find(99).is_null() && h.Find(100).is_null(),"cancelled requests get no reply");
    Check(h.fake.Count("log.tail")==0,"the dropped request never ran");
    const auto progress=h.Notes("notifications/progress");
    Check(progress.size()==1 && progress[0].at("params").at("progressToken")==7,"numeric progress tokens");
    Check(h.resumes>=1,"the bridge is resumed before each request");
}
void Launch()
{
    Harness h;
    {
        std::ofstream(h.dir/"Reloaded_Editor.exe")<<"MZ";
        std::ofstream(h.dir/"Reloaded_Editor.ini")<<"[General]\r\nEnabled=0\r\n[Mcp]\r\nEnabled=1\r\nRequireApproval=1\r\n";
    }
    auto& process=Process();
    const auto saved=process;
    std::vector<std::string> launched;
    // As Reloaded_Editor.exe does: the launcher (9100, 9101, ...) starts the
    // editor and exits, and the editor's pipe (pipePid) shows a moment later.
    unsigned long launcher=0,pipePid=5151;
    Json opened;
    std::string launcherLog;
    const auto viaLauncher=[&](const std::filesystem::path& exe,const std::string& arguments,const std::filesystem::path& folder)
    {
        launched.push_back(exe.filename().string()+" "+arguments+" in "+folder.filename().string());
        if(!launcherLog.empty())std::ofstream(h.dir/"Reloaded_Editor.exe.log")<<launcherLog;
        opened=h.fake.editors;
        if(pipePid)opened.push_back({{"pid",pipePid}});
        launcher=9100+static_cast<unsigned long>(launched.size()-1);
        return launcher;
    };
    process.launch=viaLauncher;
    process.running=[&](unsigned long pid)
    {
        if(pid!=launcher)return true;
        h.fake.editors=opened;
        return false;
    };
    process.waitExit=[](unsigned long,unsigned){return true;};
    h.fake.On("editor.state",OpenState());
    auto already=h.Call("editor_launch");
    Check(already.at("structuredContent").at("alreadyRunning")==true && launched.empty(),"a running editor is reused");
    h.fake.editors=Json::array();
    auto status=h.Call("editor_status");
    Check(status.at("structuredContent").at("settings").at("enabled")==true && status.at("structuredContent").at("settings").at("requireApproval")==true,"INI [Mcp] read");
    // Subscribers of the editor's state hear that a new one connected.
    h.Result("resources/subscribe",{{"uri","scct://editor/state"}});
    const auto oldHello=h.fake.hello;
    h.fake.hello=Bridge::HelloReply("test",5151,true,true,Bridge::OpList());
    h.Clear();
    auto started=h.Call("editor_launch",{{"waitSeconds",10}});
    Check(started.at("isError")==false && launched.size()==1 && launched[0]=="Reloaded_Editor.exe -reMcp in "+h.dir.filename().string(),"started with -reMcp in System");
    const auto announced=h.Notes("notifications/resources/updated");
    Check(announced.size()==1 && announced[0].at("params").at("uri")=="scct://editor/state","a newly connected editor is announced");
    h.Clear();
    h.Call("editor_status");
    Check(h.Notes("notifications/resources/updated").empty(),"the same editor again is not");
    h.fake.hello=oldHello;
    Check(h.fake.selected==5151 && started.at("structuredContent").at("pid")==5151 && started.at("structuredContent").at("launcher")==9100,"selects the editor the launcher started, not the launcher");
    // With an editor already running (force), the new pipe is the new editor.
    h.fake.editors=Json::array({{{"pid",4242}}});
    pipePid=6161;
    auto second=h.Call("editor_launch",{{"waitSeconds",10},{"force",true}});
    Check(second.at("isError")==false && h.fake.selected==6161 && second.at("structuredContent").at("pid")==6161,"the editor that was already running is not taken for the new one");
    // A launcher that failed says so in its log, at once rather than after the wait.
    h.fake.editors=Json::array();
    pipePid=0;
    launcherLog="Starting at 2026-10-18 10:00:00\r\nReloaded.Editor.dll not found at C:\\Game\\System\\Reloaded.Editor.dll\r\n";
    const auto failing=std::chrono::steady_clock::now();
    auto failed=h.Call("editor_launch",{{"waitSeconds",10}});
    Check(failed.at("isError")==true && Text(failed).find("Reloaded.Editor.dll not found")!=std::string::npos &&
          std::chrono::steady_clock::now()-failing<std::chrono::seconds(5),"the launcher's failure is reported from its log");
    // An old log is not this launch's.
    std::filesystem::last_write_time(h.dir/"Reloaded_Editor.exe.log",std::filesystem::file_time_type::clock::now()-std::chrono::hours(1));
    launcherLog.clear();
    pipePid=5151;
    auto stale=h.Call("editor_launch",{{"waitSeconds",10}});
    Check(stale.at("isError")==false && h.fake.selected==5151,"a log from an earlier start is ignored");
    // The legacy layout, where the started process is the editor itself.
    h.fake.editors=Json::array();
    pipePid=0;
    process.launch=[&](const std::filesystem::path& exe,const std::string& arguments,const std::filesystem::path& folder)
    {
        launched.push_back(exe.filename().string()+" "+arguments+" in "+folder.filename().string());
        h.fake.editors=Json::array({{{"pid",7171}}});
        launcher=7171;
        return launcher;
    };
    auto direct=h.Call("editor_launch",{{"waitSeconds",10}});
    Check(direct.at("isError")==false && h.fake.selected==7171,"a started process that owns the pipe is the editor");
    // Restart: save, quit, wait, start again, reopen.
    process.launch=viaLauncher;
    h.fake.editors=Json::array({{{"pid",4242}}});
    pipePid=5252;
    const auto before=launched.size();
    auto saved_state=OpenState();saved_state["mapFile"]="C:/Game/Packages/MapsEd/AquaD.sdc";saved_state["dirty"]=true;
    h.fake.Clear("editor.state");h.fake.On("editor.state",saved_state);
    h.fake.On("map.save",Json{{"file","C:/Game/Packages/MapsEd/AquaD.sdc"}});
    h.fake.On("editor.quit",[&](const Json&,const CallOptions&){h.fake.editors=Json::array();return Json(true);});
    h.fake.On("map.open",saved_state);
    auto restart=h.Call("editor_restart");
    Check(restart.at("isError")==false && launched.size()==before+1,"restarted");
    Check(h.fake.selected==5252 && restart.at("structuredContent").at("pid")==5252 && restart.at("structuredContent").at("previousPid")==4242,"the restarted editor is the one connected");
    const auto ops=h.fake.Ops();
    auto index=[&](const char* op){return std::find(ops.begin(),ops.end(),op)-ops.begin();};
    Check(index("map.save")<index("editor.quit") && index("editor.quit")<static_cast<long>(ops.size()) && h.fake.Last("map.open")->args.at("path")=="C:/Game/Packages/MapsEd/AquaD.sdc","save, quit, reopen");
    Check(h.fake.Last("editor.quit")->args.at("discard")==false && h.fake.disconnects==1,"nothing discarded; pipe dropped");
    {std::ofstream(h.dir/"Reloaded_Editor.ini")<<"[Mcp]\r\nEnabled=0\r\n";}
    h.fake.editors=Json::array();
    auto off=h.Call("editor_launch");
    Check(off.at("isError")==true && Text(off).find("Enable MCP server")!=std::string::npos && launched.size()==before+1,"an editor with MCP off is not started");
    process=saved;
}
// Every tool with an outputSchema keeps to it: results always carry
// structuredContent that fits, errors carry it only when it fits (clients
// validate it even with isError).
void Conforms(const Json& reply,const Tool& tool,const std::string& what)
{
    Check(reply.contains("result"),(tool.name+" "+what+" answers: "+reply.dump().substr(0,300)).c_str());
    const auto& result=reply.at("result");
    if(!result.value("isError",false))Check(result.contains("structuredContent"),(tool.name+" "+what+": a result has structured content").c_str());
    if(!result.contains("structuredContent"))return;
    const auto problem=Protocol::CheckStructured(tool.outputSchema,result.at("structuredContent"));
    Check(problem.empty(),(tool.name+" "+what+": "+problem+" in "+result.at("structuredContent").dump().substr(0,400)).c_str());
}
void OutputSchemas()
{
    Harness h;
    auto& memory=Tools::Memory();
    {std::lock_guard<std::mutex> g(memory.lock);memory.Reset();}
    // A working editor for each tool's success path.
    h.fake.On("editor.state",OpenState());
    h.fake.On("map.save",Json{{"file","C:/Game/Packages/MapsEd/AquaD.sdc"}});
    h.fake.On("design.build",Json(true));
    h.fake.On("mapcheck.run",Json{{"rows",Json::array()},{"summary",Json::object()}});
    h.fake.On("undo.call",Json{{"steps",1}});
    h.fake.On("authoring.apply",Json{{"identities",{{"Lamp",{{"path","MyLevel.Light5"},{"class","Engine.Light"}}}}},{"deleted",Json::array()}});
    h.fake.On("actors.query",Json{{"actors",Json::array({{{"path","MyLevel.Light1"},{"class","Engine.Light"},{"name","Light1"}}})},{"total",1}});
    h.fake.On("magic.inspect",Json{{"actor",{{"path","MyLevel.Light1"},{"class","Engine.Light"}}},{"values",{{"LightBrightness","64"}}}});
    h.fake.On("authoring.mapid",Json{{"map","unsaved:7:2"}});
    h.fake.On("mcp.plan",Json{{"steps",Json::object()},{"undo",{{"steps",1}}}});
    h.fake.On("exec",Json{{"ok",true},{"output",""}});
    h.fake.On("map.recover",Json{{"dryRun",true},{"source","OffsD"},{"destination","OffsD_Recovered.sdc"},{"merge",true},{"keepXboxOnly",false},{"imports",3},{"missing",Json::array()}});
    const Json document{{"format","scct.map-changes"},{"version",2},{"map","*"},{"operations",Json::array({{{"op","create"},{"id","Lamp"},{"class","Engine.Light"}}})}};
    const std::map<std::string,Json> working{
        {"editor_launch",Json::object()},{"editor_restart",{{"dryRun",true}}},{"editor_undo",{{"call",3}}},
        {"map_file",{{"action","save_as"},{"mapName","AQUARIUM"}}},{"map_recover",{{"source","OffsD"},{"dryRun",true}}},{"map_build",Json::object()},
        {"actors_edit",{{"edits",Json::array({{{"action","set"},{"actor","Light1"},{"properties",{{"LightBrightness","96"}}}}})}}},
        {"map_changes_apply",{{"document",document}}},{"editor_exec",{{"command","STAT FPS"}}}};
    size_t tools=0;
    for(const auto& tool:h.registry.tools)
    {
        if(!tool.outputSchema.is_object())continue;
        ++tools;
        const auto args=working.count(tool.name)?working.at(tool.name):Json::object();
        Check(working.count(tool.name)!=0,("a working call is known for "+tool.name).c_str());
        h.fake.connected=true;
        Conforms(h.Request("tools/call",{{"name",tool.name},{"arguments",args}}),tool,"working");
        Conforms(h.Request("tools/call",{{"name",tool.name},{"arguments",{{"no_such_argument",1}}}}),tool,"with a bad argument");
        h.fake.connected=false;
        Conforms(h.Request("tools/call",{{"name",tool.name},{"arguments",args}}),tool,"without an editor");
    }
    h.fake.connected=true;
    Check(tools==working.size(),"every tool with an output schema was called");
    // The tool list stays small enough for clients that load it whole.
    size_t total=0;
    const auto listed=h.Result("tools/list").at("tools");
    for(const auto& t:listed)
    {
        const auto size=t.dump().size();
        total+=size;
        Check(size<4500,(t.at("name").get<std::string>()+" is "+std::to_string(size)+" bytes in tools/list").c_str());
    }
    // 26,000 until map_query read the editor's analyses (stealth, reachability, performance) and a brush's polygons, and actors_edit moved brush vertices.
    Check(total<26800,("the session, query and escape tools take "+std::to_string(total)+" bytes").c_str());
}
// editor_undo with no arguments takes back this server's own calls, newest
// first, and never undoes blindly.
void UndoStack()
{
    Harness h;
    auto& memory=Tools::Memory();
    {std::lock_guard<std::mutex> g(memory.lock);memory.Reset();}
    h.fake.On("editor.state",OpenState());
    auto none=h.Call("editor_undo");
    Check(none.at("isError")==true && Text(none).find("no change it can still undo")!=std::string::npos && h.fake.Count("undo.steps")==0 && h.fake.Count("undo.call")==0,
          "a fresh server undoes nothing rather than the user's own edit");
    const Json document{{"format","scct.map-changes"},{"version",2},{"map","*"},{"operations",Json::array({{{"op","create"},{"id","Lamp"},{"class","Engine.Light"}}})}};
    h.fake.On("authoring.apply",Json{{"identities",Json::object()},{"deleted",Json::array()}});
    const auto first=h.Call("map_changes_apply",{{"document",document}}).at("structuredContent").at("undo").at("call").get<unsigned>();
    const auto second=h.Call("map_changes_apply",{{"document",document}}).at("structuredContent").at("undo").at("call").get<unsigned>();
    std::vector<unsigned> undone;
    h.fake.On("undo.call",[&](const Json& a,const CallOptions&){undone.push_back(a.at("call").get<unsigned>());return Json{{"steps",1}};});
    h.Call("editor_undo");
    h.Call("editor_undo");
    Check(undone==std::vector<unsigned>({second,first}),"newest call first, then the one before");
    auto empty=h.Call("editor_undo");
    Check(empty.at("isError")==true && h.fake.Count("undo.steps")==0 && undone.size()==2,"once its calls are undone, nothing more is undone");
    h.fake.On("redo.steps",Json{{"done",1}});
    h.Call("editor_undo",{{"redo",true},{"steps",1}});
    h.Call("editor_undo");
    Check(undone.size()==3 && undone.back()==first,"a redone call can be undone again");
    const auto third=h.Call("map_changes_apply",{{"document",document}}).at("structuredContent").at("undo").at("call").get<unsigned>();
    h.fake.Clear("undo.call");
    h.fake.Fail("undo.call",Bridge::Code::Refused,"MCP call is undone already.","already_undone");
    Check(h.Call("editor_undo").at("isError")==true && h.fake.Last("undo.call")->args.at("call")==third,"the newest call is tried");
    Check(h.Call("editor_undo").at("isError")==true && Text(h.Call("editor_undo")).find("no change it can still undo")!=std::string::npos && h.fake.Count("undo.steps")==0,
          "a call the editor no longer has is forgotten, not replaced by a blind undo");
    h.fake.On("undo.steps",Json{{"done",2}});
    Check(h.Call("editor_undo",{{"steps",2}}).at("isError")==false && h.fake.Last("undo.steps")->args.at("count")==2,"steps still undoes whatever made them");

    // A call this editor has no record of (unknown_call; an older DLL says
    // invalid with no reason) is forgotten, so the next editor_undo goes on
    // to the call before it instead of failing the same way for ever.
    auto apply=[&]{return h.Call("map_changes_apply",{{"document",document}}).at("structuredContent").at("undo").at("call").get<unsigned>();};
    {std::lock_guard<std::mutex> g(memory.lock);memory.Reset();}
    const auto older=apply(),stale=apply();
    h.fake.Clear("undo.call");
    h.fake.Fail("undo.call",Bridge::Code::Invalid,"This editor has no record of bridge call.","unknown_call");
    auto unknown=h.Call("editor_undo");
    Check(unknown.at("isError")==true && h.fake.Last("undo.call")->args.at("call")==stale && Text(unknown).find("forgotten")!=std::string::npos,"an unknown call is forgotten, and says so");
    h.fake.Clear("undo.call");
    h.fake.On("undo.call",[&](const Json& a,const CallOptions&){return Json{{"call",a.at("call")},{"done",2},{"steps",2}};});
    auto previous=h.Call("editor_undo");
    Check(previous.at("isError")==false && h.fake.Last("undo.call")->args.at("call")==older,"then the call before it is undone");
    Check(previous.at("structuredContent").at("next")[0].at("args").at("steps")==2,"redo puts back the steps undo.call says it undid ({call, done, steps})");
    apply();
    h.fake.Clear("undo.call");
    h.fake.Fail("undo.call",Bridge::Code::Invalid,"Bridge call 9 changed nothing that can be undone.");
    Check(h.Call("editor_undo").at("isError")==true && Text(h.Call("editor_undo")).find("no change it can still undo")!=std::string::npos,"invalid with no reason is forgotten too");
    // One that can no longer be undone whole is dropped, with what to do instead.
    const auto calls=h.fake.Count("undo.call");
    for(const char* reason:{"trimmed","partly_undone","interleaved"})
    {
        apply();
        h.fake.Clear("undo.call");
        h.fake.Fail("undo.call",Bridge::Code::Refused,"Call N cannot be undone as a whole; undo by steps instead.",reason);
        const auto broken=h.Call("editor_undo");
        Check(broken.at("isError")==true && broken.at("structuredContent").at("reason")==reason && Text(broken).find("can no longer be undone as a whole")!=std::string::npos &&
              Text(broken).find("undo by steps")!=std::string::npos,(std::string(reason)+" is explained").c_str());
        Check(Text(h.Call("editor_undo")).find("no change it can still undo")!=std::string::npos,(std::string(reason)+" is popped").c_str());
    }
    Check(h.fake.Count("undo.call")==calls+3 && h.fake.Count("undo.steps")==1,"nothing was undone in their place");
    // A call with newer steps after it stays: it is undoable once they are.
    const auto behind=apply();
    h.fake.Clear("undo.call");
    h.fake.Fail("undo.call",Bridge::Code::Refused,"Call N is not the latest change.","not_newest");
    h.Call("editor_undo");
    h.fake.Clear("undo.call");
    h.fake.On("undo.call",Json{{"call",behind},{"done",1},{"steps",1}});
    Check(h.Call("editor_undo").at("isError")==false && h.fake.Last("undo.call")->args.at("call")==behind,"a call behind newer steps is kept");
    // Another editor numbers its calls afresh: the stack is forgotten.
    apply();
    const auto saved=h.fake.hello;
    h.fake.hello=Bridge::HelloReply("test",5353,true,false,Bridge::OpList());
    const auto before=h.fake.Count("undo.call");
    auto other=h.Call("editor_undo");
    Check(other.at("isError")==true && Text(other).find("no change it can still undo")!=std::string::npos && h.fake.Count("undo.call")==before,"another editor's calls are not undone by number");
    h.fake.hello=saved;
}
// A cancelled editor_launch stops waiting at once instead of holding the
// worker for waitSeconds.
void CancelLaunch()
{
    Harness h;
    {
        std::ofstream(h.dir/"Reloaded_Editor.exe")<<"MZ";
        std::ofstream(h.dir/"Reloaded_Editor.ini")<<"[Mcp]\r\nEnabled=1\r\n";
    }
    auto& process=Process();
    const auto saved=process;
    process.launch=[](const std::filesystem::path&,const std::string&,const std::filesystem::path&){return 9100ul;};
    process.running=[](unsigned long){return true;};
    h.fake.editors=Json::array();
    const auto started=std::chrono::steady_clock::now();
    h.Send(Message(77,"tools/call",{{"name","editor_launch"},{"arguments",{{"waitSeconds",600}}},{"_meta",{{"progressToken","launch"}}}}));
    while(h.Notes("notifications/progress").empty() && std::chrono::steady_clock::now()-started<std::chrono::seconds(5)) std::this_thread::sleep_for(std::chrono::milliseconds(20));
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    h.Send(Message(nullptr,"notifications/cancelled",{{"requestId",77}}));
    h.server->Wait();
    Check(!h.Notes("notifications/progress").empty() && std::chrono::steady_clock::now()-started<std::chrono::seconds(5),"the wait ended with the cancel");
    Check(h.Find(77).is_null() && h.cancels==1,"a cancelled request gets no reply");
    // The next request runs normally.
    h.fake.On("editor.state",OpenState());
    h.fake.editors=Json::array({{{"pid",4242}}});
    Check(h.Call("editor_status").at("isError")==false,"the server goes on");
    process=saved;
}
// Subscribers hear of a change only when a call changed something.
void ChangeNotices()
{
    Harness h;
    h.fake.On("editor.state",OpenState());
    h.Result("resources/subscribe",{{"uri","scct://map/summary"}});
    h.fake.On("security.actors",Json::array());
    h.fake.On("authoring.preview",Json{{"rows",Json::array()},{"tally","nothing"}});
    h.Clear();
    h.Call("workflow_request",{{"op","security.actors"}});
    h.Call("editor_launch");
    const Json document{{"format","scct.map-changes"},{"version",2},{"map","*"},{"operations",Json::array({{{"op","create"},{"id","Lamp"},{"class","Engine.Light"}}})}};
    h.Call("map_changes_apply",{{"document",document},{"dryRun",true}});
    h.Call("map_build",{{"dryRun",true}});
    Check(h.Notes("notifications/resources/updated").empty(),"reads, previews and an editor already running change nothing");
    h.fake.On("authoring.apply",Json{{"identities",Json::object()},{"deleted",Json::array()}});
    h.Call("map_changes_apply",{{"document",document}});
    Check(h.Notes("notifications/resources/updated").size()==1,"a change is announced");
    // A plan that failed after some steps ran (rolledBack false) changed the map.
    h.Clear();
    h.fake.Fail("authoring.apply",Bridge::Code::EditorError,"Step save failed.","",Json{{"rolledBack",false}});
    h.fake.Clear("authoring.apply");
    h.fake.Fail("authoring.apply",Bridge::Code::EditorError,"Step save failed.","",Json{{"rolledBack",false}});
    Check(h.Call("map_changes_apply",{{"document",document}}).at("isError")==true && h.Notes("notifications/resources/updated").size()==1,"a partly applied change is announced too");
}
// Hints: a review window holding the editor is not worth waiting for.
void Hints()
{
    // A dialog stopped the change: the editor says what was undone and what
    // was written, so the hint must not claim a rollback.
    const auto blocked=Tools::ErrorResult(Bridge::Error(Bridge::Code::DialogBlocked,"The plan stopped at step \"save\" (map.save, in post). Nothing was undone: map.save had already run.","",
                                                        Json{{"stoppedAt","save"},{"rolledBack",false},{"wrote",Json::array({{{"op","map.save"},{"file","C:/Game/Packages/MapsEd/NEWD.sdc"}}})}}));
    const auto& said=blocked.content[0].text;
    Check(said.find("rolled back")==std::string::npos && said.find("details.rolledBack")!=std::string::npos && said.find("details.wrote")!=std::string::npos &&
          said.find("details.stoppedAt")!=std::string::npos,("the dialog_blocked hint points at the details: "+said).c_str());
    const auto pending=Tools::ErrorResult(Bridge::Error(Bridge::Code::Busy,"A change is waiting for approval in the editor.","approval_pending",Json{{"ticket","t9"}}));
    Check(pending.isError && pending.content[0].text.find("approval_wait")!=std::string::npos && pending.structured.at("details").at("ticket")=="t9","approval_pending names approval_wait and the ticket");
    Check(Tools::ErrorResult(Bridge::Error(Bridge::Code::Busy,"x","modal")).content[0].text.find("Wait a moment")!=std::string::npos,"other busy reasons are waited out");
}
// The ops workflow_request can call are documented where the agent can read them.
void OpsDoc()
{
    Harness h;
    std::string ops;
    for(const auto& file:EmbeddedFiles())if(std::string(file.path)=="docs/ops.md")ops.assign(reinterpret_cast<const char*>(file.data),file.size);
    Check(!ops.empty(),"scct://docs/ops is embedded");
    for(const auto& op:Bridge::OpPolicies())Check(ops.find("`"+std::string(op.name)+"`")!=std::string::npos,(std::string("scct://docs/ops lists ")+op.name).c_str());
    std::set<std::string> uris;
    const auto resources=h.Result("resources/list").at("resources");
    for(const auto& r:resources)uris.insert(r.at("uri").get<std::string>());
    Check(uris.count("scct://docs/ops") && uris.count("scct://docs/tool-reference") && uris.count("scct://docs/tools"),"the docs are resources");
    Check(Text(h.Call("workflow_request",{{"op","no.such"}})).find("scct://docs/ops")!=std::string::npos,"an unknown op points at the list");
    h.fake.On("editor.state",OpenState());
    Check(h.Call("editor_status").at("structuredContent").at("bridge").at("opsDoc")=="scct://docs/ops","editor_status points at it");
    const auto listed=h.Result("tools/list").at("tools");
    for(const auto& t:listed)
        if(t.at("name")=="workflow_request")Check(t.at("description").get<std::string>().find("scct://docs/ops")!=std::string::npos,"so does workflow_request");
    // plan_render and the other spec readers take a path.
    auto plan=h.Call("plan_render",{{"path","scct://examples/versus-starter"}});
    Check(plan.at("isError")==false && plan.at("structuredContent").at("source").get<std::string>().find("versus-starter")!=std::string::npos && plan.at("content").size()==2,"plan_render draws a spec from a path");
    auto wrong=h.Call("plan_render",{{"path","scct://map/spec"}});
    Check(wrong.at("isError")==true && Text(wrong).find("map_query what:\"spec\"")!=std::string::npos,"the live spec is not a path");
}
void Stub()
{
    BridgeClient client({});
#ifndef _WIN32
    bool refused=false;
    try{client.Call("editor.state",Json::object());}catch(const Bridge::Error& e){refused=e.code==Bridge::Code::NotConnected;}
    Check(refused && !client.Connected() && client.Editors().empty(),"no bridge off Windows");
#endif
    std::istringstream input("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"ping\"}\r\n\n{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"tools/list\"}\n"
                             "{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"tools/call\",\"params\":{\"name\":\"editor_status\"}}");
    Registry registry;RegisterSessionTools(registry);
    std::vector<std::string> lines;
    Server server(registry,client,{},[&](const std::string& line){lines.push_back(line);});
    Check(server.Run(input)==0 && lines.size()==3 && Json::parse(lines[1]).at("result").at("tools").size()==9,"Run serves a stream to its end");
    Check(Json::parse(lines[2]).at("result").at("structuredContent").at("connected")==false,"a request queued before the input ended is still answered");
}
int main()
{
    try{Handshake();Errors();Batches();Lists();Status();Queries();Analyses();Screenshot();Ges();Mutations();ActorsEdit();MeshEdits();BrushVertices();Escape();Resources();Approval();Cancellation();Launch();
        OutputSchemas();UndoStack();CancelLaunch();ChangeNotices();Hints();OpsDoc();Stub();}
    catch(const std::exception& e){std::cerr<<e.what()<<"\n";return 1;}
    std::cout<<"McpServer passed\n";
    return 0;
}
