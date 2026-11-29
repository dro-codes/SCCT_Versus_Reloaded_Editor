// ge.scan's pure part (Reloaded.Editor/McpGeScanModel.h): GE ADD lines read
// from a map export's top-level GE blocks, the filters, the hash that names a
// GE across scans, and what an unreadable line does.
#include "../Reloaded.Editor/McpGeScanModel.h"
#include <iostream>
#include <source_location>
using namespace Mcp;
namespace G=Mcp::GeScan;
using Json=Workflow::Json;
int checks=0;
void Check(bool value,const char* message,std::source_location where=std::source_location::current())
{
    ++checks;
    if(!value)throw std::runtime_error(std::string(message)+" (line "+std::to_string(where.line())+")");
}
template<class F> std::string Code(F f)
{
    try{f();}
    catch(const Bridge::Error& e){return e.code;}
    return {};
}

// A MAP EXPORT as the editor writes it: actors with nested blocks, the
// surfaces, then the GEs, one block per GE or several in one.
const char* kExport="\xEF\xBB\xBF" "Begin Map\r\n"
    "Begin Actor Class=LevelInfo Name=LevelInfo0\r\n"
    "    Title=\"GE ADD LG X1=9 Y1=9 Z1=9 X2=9 Y2=9 Z2=9\"\r\n"
    "End Actor\r\n"
    "Begin Actor Class=Brush Name=Brush3\r\n"
    "    Begin Brush Name=Model5\r\n"
    "       Begin PolyList\r\n"
    "          Begin Polygon\r\n"
    "             Origin   +00000.000000,+00000.000000,+00000.000000\r\n"
    "          End Polygon\r\n"
    "       End PolyList\r\n"
    "    End Brush\r\n"
    "End Actor\r\n"
    "Begin Surface\r\n"
    "End Surface\r\n"
    "Begin GE\r\n"
    "    GE ADD LG X1=-256.000000 Y1=512.000000 Z1=208.000000 X2=256.000000 Y2=512.000000 Z2=208.000000\r\n"
    "End GE\r\n"
    "Begin GE\r\n"
    "    GE ADD LADDER X1=0.000000 Y1=300.000000 Z1=0.000000 X2=0.000000 Y2=300.000000 Z2=320.000000 X3=0.000000 Y3=332.000000 Z3=0.000000\r\n"
    "    ge add zl x1=1000 y1=0 z1=600 x2=3000 y2=0 z2=300 ID=4\r\n"
    "    GE ADD HOH X1=-500 Y1=-500 Z1=400 X2=-500 Y2=500 Z2=400\r\n"
    "    GE ADD PIPE X1=40 Y1=40 Z1=0 X2=40 Y2=40 Z2=512 X3=40 Y3=72 Z3=0\r\n"
    "    GE ADD FENCE X1=0 Y1=-900 Z1=96 X2=256 Y2=-900 Z2=96\r\n"
    "    GE ADD POLE X1=700 Y1=700 Z1=0 X2=700 Y2=700 Z2=400\r\n"
    "    GE ADD LG X1=1 Y1=2 Z1=3 X2=4 Y2=5\r\n"
    "    GE SETID 3\r\n"
    "End GE\r\n"
    "End Map\r\n";

void Lines()
{
    auto ge=G::ParseAdd("  GE ADD LG X1=1 Y1=2 Z1=3 X2=4.5 Y2=-5 Z2=6e1  ");
    Check(ge && ge->kind=="LG" && ge->points.size()==2 && ge->points[1]==Workflow::Vector{4.5,-5,60} && ge->raw=="GE ADD LG X1=1 Y1=2 Z1=3 X2=4.5 Y2=-5 Z2=6e1","a GE ADD line");
    ge=G::ParseAdd("ge add ladder z1=0 y1=300 x1=0 X3=0 Y3=332 Z3=0 X2=0 Y2=300 Z2=320");
    Check(ge && ge->kind=="LADDER" && ge->points.size()==3 && ge->points[2]==Workflow::Vector{0,332,0},"any case, any order of keys");
    ge=G::ParseAdd("GE ADD ZL X1=0 Y1=0 Z1=0 X2=1 Y2=1 Z2=1 ID=4 Flags=x");
    Check(ge && ge->params.at("ID")=="4" && ge->params.at("FLAGS")=="x","other keys are kept as params");
    Check(!G::ParseAdd("GE DELETE") && !G::ParseAdd("GE ADD") && !G::ParseAdd("GE ADD X1=0") && !G::ParseAdd("Title=GE ADD LG"),"not a GE ADD");
    Check(!G::ParseAdd("GE ADD LG X1=1 Y1=2 Z1=3 X2=4 Y2=5"),"a point without its Z");
    Check(!G::ParseAdd("GE ADD LG X1=1 Y1=2 Z1=3 X3=4 Y3=5 Z3=6"),"points numbered with a gap");
    Check(!G::ParseAdd("GE ADD LG X1=1 X1=2 Y1=2 Z1=3"),"an axis twice");
    Check(!G::ParseAdd("GE ADD LG X1=abc Y1=2 Z1=3") && !G::ParseAdd("GE ADD LG X1=5000000 Y1=2 Z1=3") && !G::ParseAdd("GE ADD LG X1=nan Y1=2 Z1=3"),"numbers inside the world");
    Check(!G::ParseAdd("GE ADD LG X1=1 Y1=2 Z1=3 stray"),"a word that is not KEY=value");
    // The hash: the kind and the points to a thousandth.
    Check(G::Fixed(-0.0004)=="0.000" && G::Fixed(-2.5)=="-2.500" && G::Fixed(1234.5678)=="1234.568" && G::Fixed(0.05)=="0.050","fixed to a thousandth");
    Check(G::Canonical("lg",{{1,2,3}})=="LG 1.000 2.000 3.000","canonical text");
    const auto a=G::ParseAdd("GE ADD LG X1=1 Y1=2 Z1=3 X2=4 Y2=5 Z2=6"),b=G::ParseAdd("GE ADD LG X1=1.000000 Y1=2.0000 Z1=3 X2=4 Y2=5.0001 Z2=6");
    Check(G::Hash(a->kind,a->points)==G::Hash(b->kind,b->points) && G::Hash(a->kind,a->points).size()==16,"the same GE written another way has the same hash");
    Check(G::Hash("LG",a->points)!=G::Hash("HOH",a->points) && G::Hash("LG",a->points)!=G::Hash("LG",{a->points[1],a->points[0]}),"kind and point order count");
}

void Scanning()
{
    const auto all=G::Scan(kExport);
    Check(all.at("total")==7 && all.at("matched")==7 && all.at("returned")==7 && all.at("truncated")==false,"every GE of the top-level blocks");
    const auto& ges=all.at("ges");
    Check(ges[0].at("index")==0 && ges[0].at("kind")=="LG" && ges[0].at("points")[1]==Json::array({256,512,208}),"the ledge");
    Check(ges[1].at("kind")=="LADDER" && ges[1].at("points").size()==3 && ges[2].at("kind")=="ZL" && ges[2].at("params").at("ID")=="4","several GEs in one block, any case");
    Check(ges[6].at("kind")=="POLE" && ges[6].at("index")==6,"in export order");
    Check(ges[0].at("raw").get<std::string>().rfind("GE ADD LG X1=-256.000000",0)==0 && ges[0].at("hash")==G::Hash("LG",{{-256,512,208},{256,512,208}}),"raw line and hash");
    Check(all.at("counts")==Json{{"LG",1},{"LADDER",1},{"ZL",1},{"HOH",1},{"PIPE",1},{"FENCE",1},{"POLE",1}},"counts by kind");
    Check(all.at("unparsed").at("lines")==2 && all.at("unparsed").at("examples")[0]=="GE ADD LG X1=1 Y1=2 Z1=3 X2=4 Y2=5" && all.at("unparsed").at("examples")[1]=="GE SETID 3",
          "lines of a GE block that are no GE count as unparsed, with examples");
    Check(all.at("note").get<std::string>().find("not a stable ID")!=std::string::npos,"the result says indexes are not IDs");
    // A GE ADD in a property value, or a GE block inside an actor, is not a GE of the map.
    Check(G::Scan("Begin Map\nBegin Actor Class=X Name=Y\nBegin GE\nGE ADD LG X1=0 Y1=0 Z1=0 X2=1 Y2=0 Z2=0\nEnd GE\nEnd Actor\nEnd Map\n").at("total")==0,"only top-level GE blocks");
    Check(G::Scan("").at("total")==0 && G::Scan("Begin Map\nEnd Map").at("ges").empty(),"a map without GEs");
    // Fed a line at a time: the editor reads its export so.
    G::Scanner scanner;
    for(const char* line:{"Begin Map","Begin GE","GE ADD POLE X1=0 Y1=0 Z1=0 X2=0 Y2=0 Z2=64","End GE","End Map"})scanner.Line(line);
    Check(scanner.Total()==1 && scanner.Result().at("ges")[0].at("kind")=="POLE","line by line");
}

void Filters()
{
    // Kinds by GE ADD word or spec name.
    auto some=G::Scan(kExport,{{"kinds",{"ledge","Zipline","pipe"}}});
    Check(some.at("total")==7 && some.at("matched")==3 && some.at("counts")==Json{{"LG",1},{"PIPE",1},{"ZL",1}},"kinds");
    Check(some.at("ges")[1].at("index")==2,"an index stays the GE's place in the whole export");
    Check(G::Scan(kExport,{{"kinds","HOH"}}).at("matched")==1 && G::KindWord("Hand over hand")=="HOH" && G::KindWord("ledge-grab")=="LG","one kind, any spelling");
    // A box: a point inside it, or the line through it.
    auto boxed=G::Scan(kExport,{{"box",{{"min",{-100,-100,-100}},{"max",{100,400,100}}}}});
    std::set<std::string> kinds;for(const auto& ge:boxed.at("ges"))kinds.insert(ge.at("kind").get<std::string>());
    Check(kinds==std::set<std::string>({"LADDER","PIPE"}),"GEs with a point in the box");
    auto crossing=G::Scan(kExport,{{"box",{{"min",{-600,-10,390}},{"max",{-400,10,410}}}}});
    Check(crossing.at("matched")==1 && crossing.at("ges")[0].at("kind")=="HOH","a GE whose line crosses the box");
    Check(G::Scan(kExport,{{"box",{{"min",{100,400,0}},{"max",{-100,-100,100}}}}}).at("matched")==2,"corners in any order");
    Check(G::Scan(kExport,{{"box",{{"min",{5000,5000,5000}},{"max",{6000,6000,6000}}}}}).at("matched")==0,"nothing there");
    // At most max, and it says so.
    auto capped=G::Scan(kExport,{{"max",2}});
    Check(capped.at("returned")==2 && capped.at("matched")==7 && capped.at("truncated")==true && capped.at("counts").size()==7,"max caps the list, not the counts");
    // Bad arguments are invalid.
    Check(Code([]{G::ReadFilter({{"max",0}});})=="invalid" && Code([]{G::ReadFilter({{"max",5001}});})=="invalid" && Code([]{G::ReadFilter({{"max",2.5}});})=="invalid","max is 1-5000");
    Check(Code([]{G::ReadFilter({{"box",{{"min",{0,0}}}}});})=="invalid" && Code([]{G::ReadFilter({{"kinds",{1}}});})=="invalid" && Code([]{G::ReadFilter({{"kinds",{"--"}}});})=="invalid","box and kinds");
    Check(G::ReadFilter(Json::object()).max==500 && G::ReadFilter(Json()).kinds.empty(),"defaults");
}

int main()
{
    try{Lines();Scanning();Filters();}
    catch(const std::exception& e){std::cerr<<"FAILED: "<<e.what()<<"\n";return 1;}
    std::cout<<"McpGeScanModel tests passed ("<<checks<<" checks)\n";
    return 0;
}
