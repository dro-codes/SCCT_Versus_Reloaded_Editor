// The analysis ops' pure part (Reloaded.Editor/McpAnalysisModel.h):
// lightshadow.scan's requests, band areas per zone, regions, approaches,
// routes and samples; reach.status and reach.cells; renderbudget.scan's
// zones, hotspots, meshes and view; and their policy rows.
#include "../Reloaded.Editor/McpAnalysisModel.h"
#include <iostream>
#include <source_location>
using namespace Mcp;
namespace A=Mcp::Analysis;
namespace LS=LightShadow;
namespace RB=RenderBudget;
using Json=Workflow::Json;
int checks=0;
void Check(bool value,const std::string& message,std::source_location where=std::source_location::current())
{
    ++checks;
    if(!value)throw std::runtime_error(message+" (line "+std::to_string(where.line())+")");
}
// The bridge error a call throws: its code, or "" when it returns.
template<class F> std::string Code(F f)
{
    try{f();}
    catch(const Bridge::Error& e){return e.code;}
    return {};
}
LS::Cell Patch(double x,double y,double z,LS::Band band,double value=-1,double baked=50)
{
    LS::Cell c;c.at={x,y,z};c.band=band;c.baked=baked;c.lights=0;
    c.value=value>=0?value:band==LS::Band::Hidden?20:band==LS::Band::Partial?70:150;
    return c;
}

void ScanRequests()
{
    LS::Settings base;base.hiddenBelow=30;base.exposedFrom=90;base.cell=64;
    const auto plain=A::ReadScan(Json::object(),base);
    Check(plain.settings.hiddenBelow==30 && plain.settings.exposedFrom==90 && plain.settings.cell==64 && plain.maxPatches==0 && plain.regions==5,"the user's settings by default");
    Check(!plain.box.set && !plain.zone.set && plain.points.empty() && plain.routes.empty(),"no filters");
    const auto asked=A::ReadScan({{"thresholds",{{"hiddenBelow",50},{"exposedFrom",120}}},{"patchSize",128},{"source","lights"},{"maxPatches",10},{"regions",2},
                                  {"box",{{"min",{100,0,-10}},{"max",{0,200,10}}}},{"zone","Lobby"}},base);
    Check(asked.settings.hiddenBelow==50 && asked.settings.exposedFrom==120 && asked.settings.cell==128 && asked.settings.source==LS::Source::Lights,"thresholds, patch size and source");
    Check(asked.box.set && asked.box.lo[0]==0 && asked.box.hi[0]==100 && asked.box.Inside(50,100,0) && !asked.box.Inside(50,100,20),"a box takes its corners in either order");
    Check(asked.zone.set && asked.zone.name=="lobby" && asked.zone.Matches(3,"LOBBY") && !asked.zone.Matches(3,"Hall"),"a zone by name, any case");
    Check(A::ReadScan({{"zone",4}},base).zone.Matches(4,"x") && !A::ReadScan({{"zone",4}},base).zone.Matches(5,"x"),"a zone by number");
    Check(A::ReadScan({{"thresholds",{{"exposedFrom",200}}}},base).settings.hiddenBelow==30,"one threshold keeps the other");
    for(const Json& bad:{Json{{"thresholds",{{"hiddenBelow",100},{"exposedFrom",90}}}},Json{{"thresholds",{{"hiddenBelow",0}}}},Json{{"patchSize",8}},Json{{"patchSize",64.5}},
                         Json{{"maxPatches",-1}},Json{{"maxPatches",100000}},Json{{"source","sun"}},Json{{"box",{{"min",{0,0}}}}},Json{{"box",{{"min",{0,0,0}},{"max",{0,0,"x"}}}}},
                         Json{{"zone",true}},Json{{"zone",""}},Json{{"points",Json::array({{{"radius",10}}})}},Json{{"routes",Json::array({{{"from",{0,0,0}}}})}},
                         Json{{"points",Json(std::vector<Json>(65,Json{{"at",{0,0,0}}}))}},Json{{"thresholds",50}}})
        Check(Code([&]{A::ReadScan(bad,base);})==Bridge::Code::Invalid,"refused as invalid: "+bad.dump());
    const auto probes=A::ReadScan({{"points",Json::array({{{"id","Term1"},{"at",{0,0,100}},{"radius",512}},{{"at",{5,5,5}}}})},
                                   {"routes",Json::array({{{"id","r"},{"from",{0,0,0}},{"to",{1000,0,0}}}})}},base);
    Check(probes.points.size()==2 && probes.points[0].id=="Term1" && probes.points[0].radius==512 && probes.points[1].id=="1" && probes.points[1].radius==1024,"points with their ids and radii");
    Check(probes.routes.size()==1 && probes.routes[0].width==128,"a route is two patches wide by default");
    auto moved=base;moved.hiddenBelow=10;moved.source=LS::Source::Baked;
    Check(A::SameSampling(base,moved),"thresholds and source band the same patches again");
    moved.cell=32;
    Check(!A::SameSampling(base,moved),"a new patch size samples again");
}

void Floors()
{
    LS::Scene scene;
    auto floor=[](double x,double y,double z){LS::Floor f;f.a={x,y,z};f.b={x+100,y,z};f.c={x,y+100,z};return f;};
    scene.floors={floor(0,0,0),floor(1000,0,0),floor(0,0,500),floor(-300,0,0)};
    A::Box box;box.set=true;box.lo={0,0,-50};box.hi={200,200,50};
    A::KeepFloors(scene,box,64);
    Check(scene.floors.size()==1 && scene.floors[0].a.x==0 && scene.floors[0].a.z==0,"only the floors reaching into the box are sampled");
    LS::Scene all;all.floors={floor(0,0,0)};
    A::KeepFloors(all,A::Box{},64);
    Check(all.floors.size()==1,"no box keeps every floor");
}

void RegionsAndScan()
{
    // A 64-unit grid: an L of six exposed patches, two exposed patches apart,
    // a diagonal neighbour (not joined), the same squares one storey up
    // (not joined), hidden patches and one partly visible.
    std::vector<LS::Cell> cells;
    auto at=[](int i){return i*64.0+32;};
    for(auto [x,y]:std::vector<std::pair<int,int>>{{0,0},{1,0},{2,0},{0,1},{0,2},{0,3}})cells.push_back(Patch(at(x),at(y),0,LS::Band::Exposed));
    cells.push_back(Patch(at(5),at(5),0,LS::Band::Exposed));
    cells.push_back(Patch(at(6),at(5),40,LS::Band::Exposed));
    cells.push_back(Patch(at(1),at(1),0,LS::Band::Partial));
    cells.push_back(Patch(at(3),at(1),0,LS::Band::Exposed)); // diagonal to (2,0)
    cells.push_back(Patch(at(0),at(0),256,LS::Band::Exposed)); // a storey above
    for(int x=8;x<12;++x)cells.push_back(Patch(at(x),at(0),0,LS::Band::Hidden,20,-1));
    std::vector<size_t> kept(cells.size());
    for(size_t i=0;i<kept.size();++i)kept[i]=i;
    const auto exposed=A::Regions(cells,kept,64,LS::Band::Exposed);
    Check(exposed.size()==4,"four exposed regions: the L, the pair, the diagonal one and the storey above ("+std::to_string(exposed.size())+")");
    Check(exposed[0].patches==6 && exposed[1].patches==2 && exposed[2].patches==1 && exposed[3].patches==1,"largest first");
    Check(exposed[0].lo[0]==0 && exposed[0].hi[0]==192 && exposed[0].lo[1]==0 && exposed[0].hi[1]==256,"a region's extent is its patches' edges");
    Check(std::abs(exposed[0].sum[0]/6-(32*4+96+160)/6.0)<1e-9,"centroid");
    Check(exposed[1].lo[2]==0 && exposed[1].hi[2]==40,"a step up a slope stays joined");
    const auto hidden=A::Regions(cells,kept,64,LS::Band::Hidden);
    Check(hidden.size()==1 && hidden[0].patches==4,"one hidden run");

    std::vector<int> zoneOf(cells.size(),1);
    for(size_t i=11;i<cells.size();++i)zoneOf[i]=2;
    const std::map<int,std::string> names{{1,"Lobby"},{2,"Vault"}};
    LS::Settings s;s.cell=64;
    auto request=A::ReadScan({{"maxPatches",3},{"regions",1}},s);
    auto out=A::ScanJson(cells,zoneOf,names,request,false);
    Check(out.at("patches")==cells.size() && out.at("area").at("total")==cells.size()*4096 && out.at("area").at("exposed")==10*4096,"areas in square units");
    Check(out.at("percent").at("hidden")==Json(std::round(1000.0*4/15)/10) && out.at("percent").at("partial")==Json(6.7),"shares to a tenth");
    Check(out.at("zones").size()==2 && out.at("zones")[0].at("name")=="Lobby" && out.at("zones")[1].at("name")=="Vault" && out.at("zones")[1].at("area").at("hidden")==4*4096,"per zone");
    Check(out.at("zones")[1].at("percent").at("hidden")==100.0,"the vault is all hidden");
    Check(out.at("regions").at("exposed").at("count")==4 && out.at("regions").at("exposed").at("largest").size()==1 && out.at("regions").at("exposed").at("largest")[0].at("patches")==6,"regions capped");
    Check(out.at("regions").at("exposed").at("largest")[0].at("zoneName")=="Lobby" && out.at("regions").at("hidden").at("largest")[0].at("zone")==2,"a region's zone");
    Check(out.at("samples").size()==3 && out.at("samplesTruncated")==true && out.at("samplesStride")==5,"samples spread evenly under the cap");
    Check(out.at("samples")[0].at("band")=="exposed" && out.at("samples")[0].at("brightness")==150 && out.at("samples")[0].at("baked")==50,"a sample's band and brightness");
    Check(out.at("unbaked")==4 && out.at("truncated")==false && out.at("settings").at("patchSize")==64,"what was sampled");
    Check(!out.contains("near") && !out.contains("routes"),"no probes asked for");
    const auto notes=out.at("notes").dump();
    Check(notes.find("not the game's own visibility")!=std::string::npos && notes.find("patchSize")==std::string::npos,"an estimate, not truncated");
    Check(A::ScanJson(cells,zoneOf,names,request,true).at("notes").dump().find("larger patchSize")!=std::string::npos,"truncation says what to do");

    auto vault=A::ScanJson(cells,zoneOf,names,A::ReadScan({{"zone","vault"}},s),false);
    Check(vault.at("patches")==4 && vault.at("zones").size()==1 && vault.at("notes").dump().find("no baked lighting")!=std::string::npos,"a zone by name; unbaked floor says so");
    auto boxed=A::ScanJson(cells,zoneOf,names,A::ReadScan({{"box",{{"min",{0,0,-10}},{"max",{100,100,10}}}}},s),false);
    Check(boxed.at("patches")==4 && boxed.at("percent").at("partial")==25.0 && !boxed.contains("samples"),"a box (the storey above is outside it); samples only when asked for");
    Check(A::ScanJson({},{},names,A::ReadScan(Json::object(),s),false).at("notes").dump().find("No walkable floor")!=std::string::npos,"no floor");
    Check(Code([&]{A::CheckZone(A::ReadZone({{"zone","Attic"}}),names);})==Bridge::Code::Invalid,"an unknown zone");
    try{A::CheckZone(A::ReadZone({{"zone",9}}),names);}
    catch(const Bridge::Error& e){Check(std::string(e.what()).find("1 Lobby, 2 Vault")!=std::string::npos,"the refusal lists the zones");}

    // Near a point: its floor within the radius, and the nearest hidden patch.
    auto probes=A::ReadScan({{"points",Json::array({{{"id","T"},{"at",{at(0),at(0),80}},{"radius",200}},{{"id","V"},{"at",{at(9),at(0),80}},{"radius",100}}})},
                             {"routes",Json::array({{{"id","R"},{"from",{at(0),at(0),80}},{"to",{at(11),at(0),80}}},{{"id","up"},{"from",{at(0),at(0),900}},{"to",{at(3),at(0),900}}}})}},s);
    out=A::ScanJson(cells,zoneOf,names,probes,false);
    const auto& t=out.at("near")[0];
    Check(t.at("id")=="T" && t.at("area").at("hidden")==0 && t.at("patches")==7 && t.at("area").at("partial")==4096,"no hidden floor near T (the storey above is out of its window)");
    Check(t.at("nearestHidden").at("distance")==512 && t.at("nearestHidden").at("at")[0]==at(8),"the nearest hidden patch");
    Check(out.at("near")[1].at("percent").at("hidden")==100.0,"V stands in the dark");
    const auto& r=out.at("routes")[0];
    // Two patches wide: the row on the line and, at the corridor's edge, the row beside it.
    Check(r.at("id")=="R" && r.at("length")==704 && r.at("patches")==10 && r.at("area").at("hidden")==4*4096 && r.at("area").at("exposed")==5*4096 && r.at("area").at("partial")==4096,
          "the floor along a straight route");
    probes.routes[0].width=32;
    Check(A::ScanJson(cells,zoneOf,names,probes,false).at("routes")[0].at("patches")==7,"a narrower route keeps to its row");
    Check(out.at("routes")[1].at("patches")==0,"a route above every floor finds none");
}

void ReachReports()
{
    A::ReachReport running;
    running.status="running";running.run=3;running.teams=3;running.nodes={1200,30};running.worked={true,true};
    auto s=A::ReachStatusJson(running);
    Check(s.at("run")==3 && s.at("status")=="running" && s.at("done")==false && s.at("team")=="both","a run going on");
    Check(s.at("teams").at("spy").at("cells")==1200 && s.at("teams").at("spy").at("area")==1200*1024 && s.at("teams").at("merc").at("cells")==30,"cells so far");
    Check(!s.contains("unreachable") && s.at("notModelled").get<std::string>().find("Ladders")!=std::string::npos,"findings only when done");
    A::ReachReport done=running;
    done.status="done";done.teams=1;done.summary.both=0;done.summary.spies=900;done.summary.mercs=0;done.seconds=12.345;
    done.findings={{1,"Spies cannot reach","Term1 (computer terminal) is out of the spies' reach on foot.",{"MyLevel.Term1"}},
                   {1,"Pickup out of reach","Med1 is out of reach.",{"MyLevel.Med1"}},
                   {0,"Start reaches nothing","SpyStart2 reaches nothing.",{"MyLevel.SpyStart2"}},
                   {2,"Reachability stopped","The spy fill stopped at 150,000 cells (MaxCells).",{}}};
    s=A::ReachStatusJson(done);
    Check(s.at("done")==true && s.at("seconds")==12.3 && s.at("team")=="spies" && !s.at("teams").contains("merc"),"a spies-only run");
    Check(s.at("teams").at("spy").at("cells")==900 && s.at("cells").at("spiesOnly")==900,"done: the cells reach.cells lists");
    Check(s.at("unreachable").size()==1 && s.at("unreachable")[0].at("team")=="spy" && s.at("unreachable")[0].at("actor")=="MyLevel.Term1","an unreachable objective");
    Check(s.at("pickups").size()==1 && s.at("starts")[0].at("actor")=="MyLevel.SpyStart2" && s.at("notes").size()==1,"pickups, starts and notes");
    A::ReachReport stopped;stopped.status="stopped";stopped.message="Another map was opened.";
    Check(A::ReachStatusJson(stopped).at("message")=="Another map was opened." && A::ReachStatusJson(stopped).at("team")=="none","why it stopped");

    std::vector<Reach::Patch> patches;
    for(int i=0;i<10;++i)patches.push_back({{i*32.0+16,16,0},static_cast<unsigned>(i<4?3:i<8?1:2)});
    auto cells=A::ReachCellsJson(patches,32,1,A::Box{},100);
    Check(cells.at("total")==8 && cells.at("shown")==8 && cells.at("truncated")==false && cells.at("area")==8*1024 && cells.at("team")=="spies","spies stand on both-team and spy cells");
    Check(cells.at("cells")[0].at("teams")=="both" && cells.at("cells")[7].at("teams")=="spies","each cell says who stands there");
    cells=A::ReachCellsJson(patches,32,3,A::Box{},3);
    Check(cells.at("total")==10 && cells.at("shown")==3 && cells.at("stride")==4 && cells.at("truncated")==true && cells.at("cells")[2].at("at")[0]==8*32.0+16,"capped as an even spread");
    A::Box box;box.set=true;box.lo={0,0,-1};box.hi={100,100,1};
    Check(A::ReachCellsJson(patches,32,2,box,100).at("total")==3,"a box");
    Check(A::ReadTeams(Json::object())==3 && A::ReadTeams({{"team","spy"}})==1 && A::ReadTeams({{"team","MERCS"}})==2 && A::ReadTeams({{"team",1}})==2,"teams");
    Check(Code([]{A::ReadTeams({{"team","blue"}});})==Bridge::Code::Invalid,"an unknown team");
}

void Budget()
{
    RB::Scene scene;
    auto item=[](const std::string& name,int zone,RB::Kind kind,int triangles,const std::string& mesh,std::vector<int> materials)
    {
        RB::Item i;i.name=name;i.zone=zone;i.kind=kind;i.drawn=true;i.triangles=triangles;i.mesh=mesh;i.materials=std::move(materials);return i;
    };
    scene.materials={{"Pkg.Wall",{0}},{"Pkg.Floor",{1}}};
    scene.textures={"Pkg.T0","Pkg.T1"};
    scene.zoneNames={{1,"Lobby"},{2,"Vault"}};
    std::vector<std::string> paths;
    for(int i=0;i<5;++i){scene.items.push_back(item("Crate"+std::to_string(i),1,RB::Kind::StaticMesh,600,"Pkg.Crate",{0}));paths.push_back("MyLevel.Crate"+std::to_string(i));}
    scene.items.push_back(item("Statue",2,RB::Kind::StaticMesh,5000,"Pkg.Statue",{1}));paths.push_back("MyLevel.Statue");
    scene.items.push_back(item("Smoke",2,RB::Kind::Emitter,0,"",{}));paths.push_back("MyLevel.Smoke");
    scene.surfaces={{0,true}};
    scene.nodes={{1,0,2},{2,0,2}};
    RB::Guidelines g;g.perZone[RB::StaticMeshes]=4;g.meshTriangles=4200;
    const auto report=RB::Analyse(scene,g);
    auto out=A::BudgetJson(scene,report,paths,A::ReadBudget(Json::object()));
    Check(out.at("zonesTotal")==2 && out.at("zonesOver")==1 && out.at("zones").size()==2,"every zone, one over");
    const auto& lobby=out.at("zones")[0];
    Check(lobby.at("name")=="Lobby" && lobby.at("status")=="over" && lobby.at("over")==Json::array({"staticMeshes"}) && lobby.at("totals").at("staticMeshes")==5,"the lobby's meshes over the guideline");
    Check(lobby.at("worst").at("metric")=="staticMeshes" && lobby.at("worst").at("ratio")==1.25 && lobby.at("totals").at("triangles")==3002,"its worst metric");
    Check(out.at("hotspots").size()==2 && out.at("hotspots")[0].at("kind")=="zone" && out.at("hotspots")[0].at("actors").size()==5 && out.at("hotspots")[0].at("actors")[0]=="MyLevel.Crate0","hotspots with the actors to select");
    Check(out.at("hotspots")[1].at("kind")=="mesh" && out.at("hotspots")[1].at("actors")==Json::array({"MyLevel.Statue"}) && out.at("hotspots")[1].at("text").get<std::string>().find("5,000 triangles in one mesh")!=std::string::npos,"a heavy mesh");
    Check(out.at("meshes").at("total")==2 && out.at("meshes").at("rows")[0].at("mesh")=="Pkg.Statue" && out.at("meshes").at("rows")[1].at("copies")==5 && out.at("meshes").at("rows")[1].at("actors").size()==5,"meshes by cost");
    Check(out.at("guidelines").at("perZone").at("staticMeshes")==4 && out.at("guidelines").at("basis").get<std::string>().find("RE+ guideline")==0,"the guidelines, marked as RE+'s");
    Check(out.at("map").at("triangles")==8004 && !out.contains("view") && out.at("meshesScope")=="the whole map","the whole map");
    auto vault=A::BudgetJson(scene,report,paths,A::ReadBudget({{"zone","VAULT"},{"top",1}}));
    Check(vault.at("zones").size()==1 && vault.at("zones")[0].at("zone")==2 && vault.at("hotspots").size()==1 && vault.at("hotspots")[0].at("kind")=="mesh","one zone's rows");
    Check(vault.at("meshesScope")=="Vault" && vault.at("meshes").at("rows").size()==1 && vault.at("meshes").at("rows")[0].at("mesh")=="Pkg.Statue","its meshes, top 1");
    Check(Code([&]{A::BudgetJson(scene,report,paths,A::ReadBudget({{"zone",7}}));})==Bridge::Code::Invalid,"an unknown zone");
    Check(Code([]{A::ReadBudget({{"top",0}});})==Bridge::Code::Invalid && Code([]{A::ReadBudget({{"top",500}});})==Bridge::Code::Invalid,"top is 1 to 100");
    RB::Visibility seen;seen.cameraZone=2;seen.zones={2};
    const auto view=RB::AnalyseView(scene,seen,{5});
    out=A::BudgetJson(scene,report,paths,A::ReadBudget(Json::object()),&view,{{"name","Camera"}});
    Check(out.at("view").at("cameraZone")==2 && out.at("view").at("drawnActors")==1 && out.at("view").at("totals").at("triangles")==5002,"what the camera draws");
    Check(out.at("view").at("percentOfMap")==62.5 && out.at("view").at("meshes").at("rows")[0].at("mesh")=="Pkg.Statue" && out.at("view").at("camera").at("name")=="Camera","its share and meshes");
}

void Policies()
{
    for(const char* op:{"lightshadow.scan","reach.run","reach.status","reach.cells","renderbudget.scan"})
    {
        const auto* policy=Bridge::FindPolicy(op);
        Check(policy && policy->policy==Bridge::Policy::Read && policy->joinable,std::string(op)+" reads, and may join a plan");
        Check(!Bridge::Cancellable(op),std::string(op)+" runs to its end");
    }
}

int main()
{
    try{ScanRequests();Floors();RegionsAndScan();ReachReports();Budget();Policies();}
    catch(const std::exception& e){std::cerr<<"McpAnalysisModelTests FAILED: "<<e.what()<<"\n";return 1;}
    std::cout<<"McpAnalysisModelTests passed ("<<checks<<" checks)\n";
    return 0;
}
