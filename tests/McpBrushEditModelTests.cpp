// brush.polygons and brush.setvertices' pure part
// (Reloaded.Editor/McpBrushEditModel.h): local and world transforms, the
// planarity, convexity and closure checks, edits resolved to the vertices
// they move (every coincident one for {from, to}), the refusals with the
// polygon at fault, the fingerprint, the editor's T3D export read back, and
// the op policies.
#include "../Reloaded.Editor/McpBrushEditModel.h"
#include "../Reloaded.Editor/McpPlanModel.h"
#include <iostream>
#include <source_location>
using namespace Mcp;
namespace B=Mcp::BrushEdit;
using Json=Workflow::Json;
using V=Workflow::Vector;
int checks=0;
void Check(bool value,const char* message,std::source_location where=std::source_location::current())
{
    ++checks;
    if(!value)throw std::runtime_error(std::string(message)+" (line "+std::to_string(where.line())+")");
}
// The bridge error a call throws: code/reason, or "" when it returns.
template<class F> std::string Refusal(F f,Json* details=nullptr)
{
    try{f();}
    catch(const Bridge::Error& e){if(details)*details=e.details;return e.code+"/"+e.reason;}
    return {};
}
bool Near(const V& a,const V& b,double tolerance=1e-4){for(int i=0;i<3;++i)if(std::abs(a[i]-b[i])>tolerance)return false;return true;}

// A box as Design::Box makes it: corner bit 0 along X, 1 along Y, 2 up, each
// face wound outward.
std::vector<B::Polygon> Box(V lo,V hi)
{
    const int corners[6][4]={{1,3,7,5},{0,4,6,2},{2,6,7,3},{0,1,5,4},{4,5,7,6},{0,2,3,1}};
    std::vector<B::Polygon> faces;
    for(const auto& face:corners)
    {
        B::Polygon p;
        for(int c:face)p.push_back({c&1?hi[0]:lo[0],c&2?hi[1]:lo[1],c&4?hi[2]:lo[2]});
        faces.push_back(p);
    }
    return faces;
}
// Every face split into two triangles: always planar and convex, so only the
// solid can be concave.
std::vector<B::Polygon> Triangles(const std::vector<B::Polygon>& quads)
{
    std::vector<B::Polygon> out;
    for(const auto& q:quads){out.push_back({q[0],q[1],q[2]});out.push_back({q[0],q[2],q[3]});}
    return out;
}
B::Brush Csg(std::vector<B::Polygon> polygons){B::Brush b;b.polygons=std::move(polygons);b.csg=true;return b;}

void Transforms()
{
    const std::array<float,12> floats{1,2,3, 4,5,6, 7,8,9, 10,11,12};
    const auto c=B::FromFloats(floats);
    Check(c.origin==V{1,2,3} && c.x==V{4,5,6} && c.y==V{7,8,9} && c.z==V{10,11,12},"FCoords: origin, then the X, Y and Z axes");
    const B::Coords identity;
    Check(B::Transform(V{1.5,-2,3},identity)==V{1.5,-2,3},"the unit coords leave a point alone");
    // A brush at L: ToWorld's origin is -L (UnitCoords * Location), ToLocal's +L.
    const V at{1000,-500,64};
    B::Coords toWorld,toLocal;toWorld.origin={-at[0],-at[1],-at[2]};toLocal.origin=at;
    Check(B::Transform(V{128,128,0},toWorld)==V{1128,-372,64} && B::Transform(V{1128,-372,64},toLocal)==V{128,128,0},"a translated brush, both ways");
    // Turned a quarter about Z (yaw 16384): world = R local + L, with R taking X to Y.
    // TransformPointBy dots (p - origin) with each axis: the axes are R's rows.
    B::Coords turnWorld,turnLocal;
    turnWorld.x={0,-1,0};turnWorld.y={1,0,0};turnWorld.z={0,0,1};
    turnWorld.origin={-at[1],at[0],-at[2]}; // -R^T L
    turnLocal.x={0,1,0};turnLocal.y={-1,0,0};turnLocal.z={0,0,1};turnLocal.origin=at;
    const auto turned=B::Transform(V{100,0,0},turnWorld);
    Check(Near(turned,V{1000,-400,64}),"local +X goes to world +Y");
    Check(Near(B::Transform(turned,turnLocal),V{100,0,0}),"and back");
    Check(B::Transform(V{0.1,0,0},identity)[0]==static_cast<double>(0.1f),"the result is the float the editor stores");
    const auto list=B::Transform(Box({0,0,0},{64,64,64}),toWorld);
    Check(list.size()==6 && list[0][0]==V{1064,-500,64},"whole polygons");
}

void Polygons()
{
    const B::Polygon square{{0,0,0},{100,0,0},{100,100,0},{0,100,0}};
    Check(B::Normal(square)==V{0,0,1},"a square wound anticlockwise from above faces up");
    B::Polygon reversed(square.rbegin(),square.rend());
    Check(B::Normal(reversed)==V{0,0,-1},"wound the other way, down");
    Check(B::Normal({{0,0,0},{1,0,0},{2,0,0}})==V{},"no area, no normal");
    double distance=0;
    Check(B::OffPlane(square,distance)>=0 && distance==0,"a square is planar");
    B::Polygon lifted=square;lifted[2][2]=40;
    Check(B::OffPlane(lifted,distance)>=0 && distance>9.6 && distance<9.7,"one corner up 40: each corner 9.6 off the plane through the centre along the normal");
    lifted[2][2]=0.3;
    Check(B::OffPlane(lifted,distance)>=0 && distance<=B::kOnPlane,"within THRESH_POINT_ON_PLANE");
    Check(B::Reflex(square)==-1,"a square is convex");
    Check(B::Reflex({{0,0,0},{50,0,0},{100,0,0},{100,100,0},{0,100,0}})==-1,"a T-junction's point on an edge is allowed");
    size_t edge=99;
    const B::Polygon dart{{0,0,0},{100,0,0},{25,25,0},{0,100,0}};
    Check(B::Reflex(dart,&edge)>=0 && edge<4,"a dart is concave");
    Check(B::Reflex({{0,0,0},{100,100,0},{100,0,0},{0,50,0}})>=0,"a bow tie is not convex");
    Check(!B::Cleanup({{0,0,0},{100,100,0},{100,0,0},{0,100,0}}).empty(),"one whose halves cancel has no area, which the cleanup drops");
    B::Polygon star;
    for(int i=0;i<5;++i){const double angle=(i*2%5)*2*3.14159265358979/5;star.push_back({100*std::cos(angle),100*std::sin(angle),0});}
    Check(B::Reflex(star)>=0,"nor a pentagram, though it turns the same way at every corner");
    Check(B::Cleanup(square).empty(),"the editor keeps a square whole");
    Check(!B::Cleanup({{0,0,0},{0.001,0,0},{100,0,0},{0,100,0}}).empty(),"two neighbours within 0.002 merge");
    Check(!B::Cleanup({{0,0,0},{100,0,0},{200,0,0}}).empty(),"a polygon with no area is dropped");
    B::Polygon many;for(int i=0;i<17;++i){const double angle=i*2*3.14159265358979/17;many.push_back({100*std::cos(angle),100*std::sin(angle),0});}
    Check(!B::Cleanup(many).empty(),"17 vertices are too many");
}

void Solids()
{
    const auto box=Box({0,0,0},{256,128,64});
    for(const auto& face:box)
    {
        const auto n=B::Normal(face),c=B::Centre(face);
        Check(B::Dot(B::Sub(c,V{128,64,32}),n)>0,"the box's faces face outward");
    }
    Check(B::Closed(box) && B::OpenEdges(box).empty(),"a box is closed");
    Check(B::SolidShape(box)==B::Shape::Convex,"and convex");
    auto open=box;open.pop_back();
    const auto edges=B::OpenEdges(open);
    Check(!B::Closed(open) && edges.size()==4,"a box without its bottom has four open edges");
    Check(!B::Closed({{{0,0,0},{100,0,0},{100,100,0},{0,100,0}}}),"a sheet is not closed");
    Check(!B::Closed({}),"nothing is not closed");
    // The +X face split in two along Z: its neighbours' long edges are run
    // back along by two shorter ones each (T-junctions).
    auto split=box;
    split[0]={{256,0,0},{256,128,0},{256,128,32},{256,0,32}};
    split.push_back({{256,0,32},{256,128,32},{256,128,64},{256,0,64}});
    Check(B::Closed(split),"T-junctions close");
    split.back()[2]={256,128,63};split.back()[3]={256,0,63};
    Check(!B::Closed(split),"a gap along a T-junction does not");
    // Corners a few thousandths apart are one.
    auto noisy=box;noisy[0][0][0]+=0.004;
    Check(B::Closed(noisy),"corners welded within 0.01");
    auto dented=Triangles(box);
    Check(B::Closed(dented) && B::SolidShape(dented)==B::Shape::Convex,"a box of triangles is closed and convex");
    for(auto& p:dented)for(auto& v:p)if(v==V{256,128,64})v={240,112,48};
    B::Bulge bulge;
    Check(B::Closed(dented) && B::SolidShape(dented,&bulge)==B::Shape::Concave && bulge.distance>B::kOnPlane,"a corner pushed in makes it concave");
}

void Edits()
{
    auto code=[](const Json& edits){return Refusal([&]{B::ParseEdits(edits);});};
    Check(code(Json::array())=="invalid/" && code(Json::object())=="invalid/" && code(nullptr)=="invalid/","edits is a non-empty list");
    Check(code(Json::array({{{"to",{0,0,0}}}}))=="invalid/","an edit names its vertex");
    Check(code(Json::array({{{"from",{0,0,0}}}}))=="invalid/","and where it goes");
    Check(code(Json::array({{{"from",{0,0,0}},{"polygon",0},{"vertex",0},{"to",{1,1,1}}}}))=="invalid/","by from or by polygon and vertex, not both");
    Check(code(Json::array({{{"polygon",0},{"to",{1,1,1}}}}))=="invalid/","polygon needs vertex");
    Check(code(Json::array({{{"polygon",-1},{"vertex",0},{"to",{1,1,1}}}}))=="invalid/" && code(Json::array({{{"polygon",0.5},{"vertex",0},{"to",{1,1,1}}}}))=="invalid/","indices are whole and from 0");
    Check(code(Json::array({{{"from",{0,0}},{"to",{1,1,1}}}}))=="invalid/" && code(Json::array({{{"from",{0,0,"x"}},{"to",{1,1,1}}}}))=="invalid/","[x, y, z]");
    Check(code(Json::array({{{"from",{0,0,0}},{"to",{1,1,2000000}}}}))=="invalid/","inside Map JSON's range");
    Check(code(Json::array({{{"from",{0,0,0}},{"to",{1,1,1}},{"by",1}}}))=="invalid/","nothing else");
    try{B::ParseEdits(Json::array({{{"from",{0,0,0}},{"to",{1,1}}}}),"vertices");Check(false,"refused");}
    catch(const Bridge::Error& e){Check(std::string(e.what()).find("vertices[0].to")!=std::string::npos,"messages name the list as the caller calls it");}
    const auto parsed=B::ParseEdits(Json::array({{{"from",{0,0,64}},{"to",{0,0,128}}},{{"polygon",4},{"vertex",2},{"to",{1,2,3}}}}));
    Check(parsed.size()==2 && !parsed[0].at && parsed[0].from==V{0,0,64} && parsed[1].at && parsed[1].polygon==4 && parsed[1].vertex==2 && parsed[1].to==V{1,2,3},"both forms");

    const auto box=Box({0,0,0},{256,128,64});
    const auto corner=B::Resolve(box,B::ParseEdits(Json::array({{{"from",{256,128,64}},{"to",{256,128,96}}}})));
    Check(corner.size()==3,"a box's corner is in three polygons, and moves in all of them");
    for(const auto& [at,to]:corner)Check(box[at.first][at.second]==V{256,128,64} && to==V{256,128,96},"each copy of the corner");
    Check(B::Resolve(box,B::ParseEdits(Json::array({{{"from",{256.05,128,64}},{"to",{0,0,0}}}}))).size()==3,"from within 0.1");
    Json details;
    try{B::Resolve(box,B::ParseEdits(Json::array({{{"from",{250,128,64}},{"to",{0,0,0}}}})));Check(false,"refused");}
    catch(const Bridge::Error& e){Check(e.code=="invalid" && e.reason=="no_vertex" && std::string(e.what()).find("[256, 128, 64]")!=std::string::npos,"no vertex there: the nearest is named");}
    Check(Refusal([&]{B::Resolve(box,B::ParseEdits(Json::array({{{"polygon",6},{"vertex",0},{"to",{0,0,0}}}})));})=="invalid/no_vertex","polygon out of range");
    Check(Refusal([&]{B::Resolve(box,B::ParseEdits(Json::array({{{"polygon",0},{"vertex",4},{"to",{0,0,0}}}})));})=="invalid/no_vertex","vertex out of range");
    Check(Refusal([&]{B::Resolve(box,B::ParseEdits(Json::array({{{"from",{256,128,64}},{"to",{0,0,0}}},{{"polygon",0},{"vertex",2},{"to",{1,0,0}}}})));},&details)=="invalid/conflicting_edits" &&
          details.at("edit")==1,"two edits moving one vertex to different places");
    Check(B::Resolve(box,B::ParseEdits(Json::array({{{"from",{256,128,64}},{"to",{0,0,0}}},{{"polygon",0},{"vertex",2},{"to",{0,0,0}}}}))).size()==3,"or to the same place");
}

void Plans()
{
    // Raise the box's top edge along +X by 64: four polygons change, all
    // still planar and convex, the brush closed and convex.
    const auto box=Box({0,0,0},{256,128,64});
    const Json raise=Json::array({{{"from",{256,0,64}},{"to",{256,0,128}}},{{"from",{256,128,64}},{"to",{256,128,128}}}});
    auto planned=B::Plan(Csg(box),raise,true);
    Check(planned.moved.size()==6 && planned.polygons==std::vector<size_t>({0,2,3,4}),"two corners: six vertices of four polygons");
    Check(planned.closed && planned.convex && B::Closed(planned.after) && B::SolidShape(planned.after)==B::Shape::Convex,"closed and convex before and after");
    for(const auto& m:planned.moved)Check(m.to[2]==128 && m.from[2]==64,"each from and to (local)");
    Check(B::Fingerprint(planned.after)!=B::Fingerprint(box),"the fingerprint follows the vertices");
    // Already there: nothing to move.
    const auto same=B::Plan(Csg(box),Json::array({{{"from",{256,0,64}},{"to",{256,0,64}}}}),true);
    Check(same.moved.empty() && same.polygons.empty(),"a move to where the vertex is moves nothing");

    Json details;
    // One corner alone up: the top polygon (4) bends.
    Check(Refusal([&]{B::Plan(Csg(box),Json::array({{{"from",{256,128,64}},{"to",{256,128,128}}}}),true);},&details)=="refused/non_planar" && details.at("polygon")==4 &&
          details.at("distance").get<double>()>15,"one corner up: the top would bend 15 units");
    // One copy of a shared corner, slid within the top's plane: the top stays flat, the brush opens.
    Check(Refusal([&]{B::Plan(Csg(box),Json::array({{{"polygon",4},{"vertex",2},{"to",{300,128,64}}}}),true);},&details)=="refused/not_closed" && details.at("polygon")==4,
          "one copy of a corner opens a closed CSG brush, at the polygon the edit changed");
    B::Brush volume;volume.polygons=box;
    Check(B::Plan(volume,Json::array({{{"polygon",4},{"vertex",2},{"to",{300,128,64}}}}),true).moved.size()==1,"a brush that is not CSG may open");
    auto open=box;open.pop_back();
    Check(B::Plan(Csg(open),Json::array({{{"polygon",4},{"vertex",2},{"to",{300,128,64}}}}),true).moved.size()==1,"nor need a CSG brush that was open close");
    // Polygon checks.
    const std::vector<B::Polygon> sheet{{{0,0,0},{100,0,0},{100,100,0},{0,100,0}}};
    B::Brush flat;flat.polygons=sheet;
    Check(Refusal([&]{B::Plan(flat,Json::array({{{"polygon",0},{"vertex",2},{"to",{25,25,0}}}}),false);},&details)=="refused/non_convex" && details.at("polygon")==0 && details.contains("vertex"),
          "a dart is not convex");
    Check(Refusal([&]{B::Plan(flat,Json::array({{{"polygon",0},{"vertex",2},{"to",{100,100,40}}}}),false);})=="refused/non_planar","a sheet bent");
    Check(Refusal([&]{B::Plan(flat,Json::array({{{"polygon",0},{"vertex",1},{"to",{0,0,0}}}}),false);})=="refused/degenerate","a vertex onto its neighbour");
    B::Brush triangle;triangle.polygons={{{0,0,0},{100,0,0},{0,100,0}}};
    Check(Refusal([&]{B::Plan(triangle,Json::array({{{"polygon",0},{"vertex",2},{"to",{0,-100,0}}}}),false);})=="refused/flipped","a triangle turned inside out");
    // A box of triangles: every polygon stays flat and convex, but a corner
    // pushed in makes the brush concave.
    const auto triangles=Triangles(box);
    Check(Refusal([&]{B::Plan(Csg(triangles),Json::array({{{"from",{256,128,64}},{"to",{240,112,48}}}}),false);},&details)=="refused/non_convex" && details.contains("distance") &&
          !details.contains("vertex"),"a convex CSG brush stays convex");
    // One that was concave may stay so.
    auto dented=triangles;
    for(auto& p:dented)for(auto& v:p)if(v==V{256,128,64})v={240,112,48};
    Check(B::Plan(Csg(dented),Json::array({{{"from",{0,0,0}},{"to",{0,0,-16}}}}),false).moved.size()==6,"a concave brush is not held to convexity");

    // World space: the brush at (1000, -500, 0).
    B::Brush placed=Csg(box);
    placed.toWorld.origin={-1000,500,0};placed.toLocal.origin={1000,-500,0};
    const auto world=B::Plan(placed,Json::array({{{"from",{1256,-500,64}},{"to",{1256,-500,128}}},{{"from",{1256,-372,64}},{"to",{1256,-372,128}}}}),true);
    Check(world.moved.size()==6 && world.moved[0].to[0]==256 && world.moved[0].to[2]==128,"world edits land in local space");
    Check(Refusal([&]{B::Plan(placed,raise,true);})=="invalid/no_vertex","local positions are not world ones");
    Check(B::Plan(placed,raise,false).moved.size()==6,"unless space is local");
    Check(B::World(nullptr) && B::World("world") && !B::World("local") && Refusal([]{B::World("up");})=="invalid/","space");
    // The stored float.
    const auto fine=B::Plan(volume,Json::array({{{"polygon",4},{"vertex",2},{"to",{256.1,128,64}}}}),false);
    Check(fine.moved.size()==1 && fine.moved[0].to[0]==static_cast<double>(256.1f),"moves are kept as floats");
}

void Fingerprints()
{
    const auto box=Box({0,0,0},{64,64,64});
    const auto f=B::Fingerprint(box);
    Check(f.size()==16 && f.find_first_not_of("0123456789abcdef")==std::string::npos,"16 hex digits");
    Check(B::Fingerprint(box)==f,"the same polygons, the same fingerprint");
    auto moved=box;moved[3][1][0]=64.0001;
    Check(B::Fingerprint(moved)!=f,"a vertex a float step away differs");
    auto fewer=box;fewer.pop_back();
    Check(B::Fingerprint(fewer)!=f,"a polygon fewer differs");
}

void Export()
{
    const std::string text=
        "Begin PolyList\r\n"
        "   Begin Polygon Texture=SCCT_Walls.Concrete.Grey Flags=32 Link=0\r\n"
        "      Origin   +00128.000000,-00064.000000,+00032.000000\r\n"
        "      Normal   +00001.000000,+00000.000000,+00000.000000\r\n"
        "      Pan      U=4 V=-8\r\n"
        "      TextureU +00000.000000,+00001.000000,+00000.000000\r\n"
        "      TextureV +00000.000000,+00000.000000,-00001.000000\r\n"
        "      Vertex   +00128.000000,-00064.000000,-00032.000000\r\n"
        "      Vertex   +00128.000000,+00064.000000,-00032.000000\r\n"
        "      Vertex   +00128.000000,+00064.000000,+00032.000000\r\n"
        "      Vertex   +00128.000000,-00064.000000,+00032.000000\r\n"
        "   End Polygon\r\n"
        "   Begin Polygon Item=OUTSIDE Flags=0\r\n"
        "      Origin   +00000.000000,+00000.000000,+00000.000000\r\n"
        "      Vertex   +00000.000000,+00000.000000,+00000.000000\r\n"
        "      Vertex   +00001.000000,+00000.000000,+00000.000000\r\n"
        "      Vertex   +00000.000000,+00001.000000,+00000.000000\r\n"
        "   End Polygon\r\n"
        "   Begin Polygon Texture=\"My Pack.Odd Name\" Flags=-2147483648\r\n"
        "      Vertex   +00000.000000,+00000.000000,+00000.000000\r\n"
        "      Vertex   +00001.000000,+00000.000000,+00000.000000\r\n"
        "      Vertex   +00000.000000,+00001.000000,+00000.000000\r\n"
        "   End Polygon\r\n"
        "   Begin Polygon Texture=None\r\n"
        "   End Polygon\r\n"
        "End PolyList\r\n";
    const auto list=B::ParsePolyList(text);
    Check(list.size()==4,"four polygons");
    Check(list[0].texture=="SCCT_Walls.Concrete.Grey" && list[0].vertices==4 && list[0].origin && list[0].base==V{128,-64,32},"texture, vertex count, origin");
    Check(list[0].axes && list[0].textureU==V{0,1,0} && list[0].textureV==V{0,0,-1} && list[0].pan && list[0].panU==4 && list[0].panV==-8,"texture axes and pan");
    Check(list[1].texture.empty() && list[1].vertices==3 && !list[1].axes && !list[1].pan,"no texture");
    Check(list[2].texture=="My Pack.Odd Name","a quoted texture");
    Check(list[3].texture.empty() && list[3].vertices==0,"Texture=None is none");
    Check(B::ParsePolyList("garbage\nVertex 1,2,3\n").empty(),"nothing outside a polygon");
}

void Description()
{
    B::Snapshot s;
    s.brush={{"path","MyLevel.Brush3"},{"class","Engine.Brush"}};
    s.csgOper=1;s.csg=true;s.location={1000,-500,0};
    s.toWorld.origin={-1000,500,0};s.toLocal.origin={1000,-500,0};
    s.polyFlags=0u;
    for(const auto& p:Box({0,0,0},{256,128,64}))
    {
        B::Face f;f.vertices=p;f.flags=p==Box({0,0,0},{256,128,64})[4]?32u:0u;f.exported=true;f.surface.texture="SCCT_Walls.Concrete.Grey";
        f.surface.origin=true;f.surface.base={1,2,3};f.surface.axes=true;f.surface.textureU={1,0,0};f.surface.textureV={0,-1,0};
        s.faces.push_back(f);
    }
    auto world=B::Describe(s,true,256);
    Check(world.at("brush").at("path")=="MyLevel.Brush3" && world.at("csg")=="add" && world.at("csgOper")==1 && world.at("location")==Json::array({1000,-500,0}),"the brush, its CSG and location");
    Check(world.at("space")=="world" && world.at("closed")==true && world.at("convex")==true && world.at("polygonCount")==6 && world.at("vertexCount")==24,"space, closed, convex, counts");
    Check(world.at("fingerprint")==B::Fingerprint(B::LocalPolygons(s)),"the fingerprint of the local polygons");
    const auto& top=world.at("polygons")[4];
    Check(top.at("index")==4 && top.at("vertices")[0]==Json::array({1000,-500,64}) && top.at("normal")==Json::array({0,0,1}) && top.at("flags")==32,"a polygon in world space");
    Check(top.at("texture")=="SCCT_Walls.Concrete.Grey" && !top.contains("origin") && !top.contains("textureU"),"its texture, but not its alignment, in world space");
    Check(!world.contains("notes") && !world.contains("truncated") && !world.contains("prePivot") && world.at("polyFlags")==0,"nothing to note");
    auto local=B::Describe(s,false,2);
    Check(local.at("polygons").size()==2 && local.at("truncated")==true && local.at("shown")==2 && local.at("polygonCount")==6,"capped at max");
    Check(local.at("polygons")[0].at("vertices")[0]==Json::array({256,0,0}) && local.at("polygons")[0].at("origin")==Json::array({1,2,3}) &&
          local.at("polygons")[0].at("textureV")==Json::array({0,-1,0}),"local space carries the alignment a polygons brush takes");
    s.rotation={0,16384,0};s.faces[2].exported=false;
    s.faces[0].vertices[0]={256,0,0.004};
    auto noted=B::Describe(s,true,256);
    Check(noted.at("notes").size()==2,"a rotated brush and textures that did not match are noted");
    Check(noted.at("polygons")[0].at("vertices")[0]==Json::array({1256,-500,0.004}),"tidied to a ten-thousandth");
    s.faces.pop_back();
    Check(B::Describe(s,true,256).at("closed")==false && B::Describe(s,true,256).at("notes").size()==3,"an open CSG brush is noted");
    Check(std::string(B::CsgName(2))=="subtract" && std::string(B::CsgName(9))=="unknown","CSG names");
    Check(B::Number(127.99999)=="128" && B::Number(-0.00001)=="0" && B::Number(12.5)=="12.5" && B::Number(1234.5678)=="1234.5678","numbers in messages");
}

void Policies()
{
    const auto* read=Bridge::FindPolicy("brush.polygons");
    const auto* write=Bridge::FindPolicy("brush.setvertices");
    Check(read && read->policy==Bridge::Policy::Read && read->joinable,"brush.polygons reads");
    Check(write && write->policy==Bridge::Policy::Undoable && write->joinable,"brush.setvertices is undoable and joins a plan's Undo step");
    Check(Bridge::PreviewsItself("brush.setvertices") && !Bridge::Cancellable("brush.setvertices"),"its dry run makes its checks");
    const auto single=Plan::Single("brush.setvertices",{{"brush","Brush3"},{"edits",Json::array()}},"raise");
    Check(single.contains("steps") && single.at("steps")[0].at("op")=="brush.setvertices","one call is a one-step plan in steps");
    Plan::Check({{"steps",Json::array({{{"id","a"},{"op","brush.polygons"},{"args",Json::object()}},{{"id","b"},{"op","brush.setvertices"},{"args",Json::object()}}})}});
}

int main()
{
    try{Transforms();Polygons();Solids();Edits();Plans();Fingerprints();Export();Description();Policies();}
    catch(const std::exception& e){std::cerr<<"McpBrushEditModelTests FAILED: "<<e.what()<<"\n";return 1;}
    std::cout<<"McpBrushEditModelTests passed ("<<checks<<" checks)\n";
    return 0;
}
