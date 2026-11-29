// view_screenshot's GE overlay (Reloaded.Editor.Mcp/ViewOverlay.h): the
// camera view.screenshot reports, world points projected onto the picture as
// the editor's perspective and top viewports draw them, segments cut to what
// the picture shows, and the GEs drawn with their labels into a PNG.
#include "../Reloaded.Editor.Mcp/ViewOverlay.h"
#include <iostream>
#include <source_location>
using namespace Mcp;
using Json=Workflow::Json;
using Workflow::Vector;
int checks=0;
void Check(bool value,const char* message,std::source_location where=std::source_location::current())
{
    ++checks;
    if(!value)throw std::runtime_error(std::string(message)+" (line "+std::to_string(where.line())+")");
}
template<class F> void Reject(F f,const std::string& expected,std::source_location where=std::source_location::current())
{
    bool caught=false;
    try{f();}catch(const std::exception& e){caught=true;if(std::string(e.what()).find(expected)==std::string::npos)throw std::runtime_error("line "+std::to_string(where.line())+": wrong error: "+e.what());}
    if(!caught)throw std::runtime_error("invalid input accepted at line "+std::to_string(where.line()));
}
bool Near(double a,double b,double tolerance=1e-6){return std::abs(a-b)<=tolerance;}
bool Near(const std::optional<Overlay::Pixel>& p,double x,double y,double tolerance=1e-6){return p && Near(p->x,x,tolerance) && Near(p->y,y,tolerance);}
// A view.screenshot reply without its PNG.
Json Shot(Vector at,std::array<int,3> rotation,int width,int height,int mode=5,double fov=90,double zoom=10000)
{
    return {{"width",width},{"height",height},{"viewport",mode==13?"top":"perspective"},
            {"camera",{{"location",at},{"rotation",rotation},{"mode",mode},{"FovAngle",fov},{"OrthoZoom",zoom}}}};
}
bool Colour(const Image::Rgba& image,int x,int y,Render::Colour c,int tolerance=40)
{
    const auto* p=image.At(x,y);
    return std::abs(p[0]-c.r)<=tolerance && std::abs(p[1]-c.g)<=tolerance && std::abs(p[2]-c.b)<=tolerance;
}

void Axes()
{
    Overlay::Camera c;
    Overlay::Aim(c,0,0,0);
    Check(c.forward==Vector{1,0,0} && Near(c.right[1],1) && Near(c.up[2],1),"no rotation looks down +X with +Y to the right and Z up (left-handed)");
    Overlay::Aim(c,0,16384,0);
    Check(Near(c.forward[1],1) && Near(c.right[0],-1) && Near(c.up[2],1),"a quarter turn of yaw looks down +Y with -X to the right");
    Overlay::Aim(c,-16384,0,0);
    Check(Near(c.forward[2],-1) && Near(c.right[1],1) && Near(c.up[0],1),"pitch -16384 looks straight down, +X up the picture");
    Overlay::Aim(c,0,0,16384);
    Check(Near(c.right[2],-1) && Near(c.up[1],1),"roll turns the picture about the view");
}

void Projection()
{
    // Perspective, FovAngle across the width, square pixels.
    auto c=Overlay::ReadCamera(Shot({0,0,0},{0,0,0},800,600));
    Check(!c.top && c.fov==90 && c.width==800,"a perspective camera");
    Check(Near(Overlay::Project(c,{100,0,0}),400,300),"straight ahead is the picture's centre");
    Check(Near(Overlay::Project(c,{100,100,0}),800,300),"45 degrees right is the right edge at FovAngle 90");
    Check(Near(Overlay::Project(c,{100,0,75}),400,0),"up is up, with the width's focal length");
    Check(!Overlay::Project(c,{-100,0,0}) && !Overlay::Project(c,{2,0,0}),"behind the camera, or nearer than the near plane, has no pixel");
    c=Overlay::ReadCamera(Shot({0,0,0},{0,0,0},400,300));
    Check(Near(Overlay::Project(c,{100,100,0}),400,150),"a smaller picture of the same view scales alike");
    c=Overlay::ReadCamera(Shot({0,0,0},{0,0,0},800,600,5,60));
    Check(Near(Overlay::Project(c,{100,100/std::sqrt(3.0),0}),800,300),"FovAngle 60");
    c=Overlay::ReadCamera(Shot({0,0,1000},{-16384,0,0},800,600));
    Check(Near(Overlay::Project(c,{100,50,0}),420,260),"looking down: +Y right, +X up the picture");
    // The top view: OrthoZoom / 15 units across, world Y down the picture.
    c=Overlay::ReadCamera(Shot({1000,2000,5000},{-16384,16384,0},800,600,13,90,12000));
    Check(c.top,"mode 13 is the top view");
    Check(Near(Overlay::Project(c,{1000,2000,0}),400,300) && Near(Overlay::Project(c,{1100,2050,-300}),500,350),"one unit a pixel at OrthoZoom 15 x width");
    c=Overlay::ReadCamera(Shot({1000,2000,5000},{0,0,0},400,300,13,90,12000));
    Check(Near(Overlay::Project(c,{1100,2050,0}),250,175),"the same view in a picture half the size: half the pixels");
    Reject([]{Overlay::ReadCamera(Json{{"width",640},{"height",480},{"png","x"}});},"did not report the screenshot's camera");
    Reject([]{Overlay::ReadCamera(Shot({0,0,0},{0,0,0},0,480));},"no size");
    Reject([]{Overlay::ReadCamera(Shot({0,0,0},{0,0,0},640,480,5,0));},"out of range");
}

void Segments()
{
    const auto c=Overlay::ReadCamera(Shot({0,0,0},{0,0,0},800,600));
    auto s=Overlay::Segment(c,{100,-50,0},{100,50,0});
    Check(s && Near(s->first.x,200) && Near(s->second.x,600),"a segment in view is its two pixels");
    s=Overlay::Segment(c,{-100,0,0},{100,0,0});
    Check(s && Near(s->second.x,400) && Near(s->first.x,400) && Near(s->first.y,300),"one end behind the camera is cut at the near plane");
    s=Overlay::Segment(c,{100,-1000,0},{100,1000,0});
    Check(s && Near(s->first.x,-2) && Near(s->second.x,802),"a long segment is cut to the picture and its margin");
    Check(!Overlay::Segment(c,{-100,0,0},{-50,10,0}),"behind the camera");
    Check(!Overlay::Segment(c,{100,500,0},{100,600,0}),"off to the side");
    const auto top=Overlay::ReadCamera(Shot({0,0,0},{0,0,0},800,600,13,90,12000));
    s=Overlay::Segment(top,{-100,0,9000},{100,0,-9000});
    Check(s && Near(s->first.x,300) && Near(s->second.x,500),"a top view draws at any height");
}

void Drawing()
{
    // A dark 200x150 top view, two units a pixel, centred on the origin.
    const auto shot=Shot({0,0,3000},{-16384,0,0},200,150,13,90,6000);
    const auto camera=Overlay::ReadCamera(shot);
    const Json ges=Json::array({
        {{"index",0},{"kind","LG"},{"points",{{-160,0,200},{160,0,200}}}},
        {{"index",1},{"kind","LADDER"},{"points",{{0,100,0},{0,100,256},{40,100,0}}}},
        {{"index",2},{"kind","ZL"},{"points",{{5000,5000,0},{6000,5000,0}}}},
        {{"kind","POLE"},{"points",{{0,0,0}}}},
        {{"kind","LG"},{"points","no"}}});
    Image::Rgba image(200,150,{20,20,20,255});
    const auto stats=Overlay::DrawGes(image,camera,ges);
    Check(stats.at("drawn")==2 && stats.at("offscreen")==1 && stats.at("unreadable")==2,"drawn, off the picture, unreadable");
    Check(Colour(image,60,75,Overlay::KindColour("LG")) && Colour(image,140,75,Overlay::KindColour("LG")),"the ledge's line, in the ledge colour");
    Check(Colour(image,110,125,Overlay::KindColour("LADDER")),"the ladder's foot joined to its side point");
    // The labels: "ledge 0" above the ledge's middle, in its colour, over a halo.
    bool label=false;
    for(int y=60;y<72;++y)for(int x=100;x<150;++x)label=label || Colour(image,x,y,Overlay::KindColour("LG"),10);
    Check(label,"a kind label by the line");
    Check(Colour(image,10,10,{20,20,20}),"the rest of the picture is untouched");
    // Through PNG, as view_screenshot does it.
    Image::Rgba blank(320,240,{0,0,0,255});
    Json drawn;
    auto png=Overlay::DrawGesPng(Image::EncodePng(blank),Shot({0,0,0},{0,0,0},320,240),
                                 Json::array({{{"index",7},{"kind","HOH"},{"points",{{200,-100,0},{200,100,0}}}}}),drawn);
    const auto back=Image::DecodePng(png);
    Check(drawn.at("drawn")==1 && back.width==320 && Colour(back,160,120,Overlay::KindColour("HOH")),"a PNG in, the GE drawn on it, a PNG out");
    // The picture's own size decides, whatever the reply says.
    png=Overlay::DrawGesPng(Image::EncodePng(Image::Rgba(160,120,{0,0,0,255})),Shot({0,0,0},{0,0,0},320,240),
                            Json::array({{{"kind","HOH"},{"points",{{200,-100,0},{200,100,0}}}}}),drawn);
    Check(Colour(Image::DecodePng(png),80,60,Overlay::KindColour("HOH")),"projected onto the picture as sent");
    Reject([&]{Overlay::DrawGesPng(Image::EncodePng(blank),Json{{"width",320},{"height",240}},ges,drawn);},"camera");
}

int main()
{
    try{Axes();Projection();Segments();Drawing();}
    catch(const std::exception& e){std::cerr<<"FAILED: "<<e.what()<<"\n";return 1;}
    std::cout<<"ViewOverlay tests passed ("<<checks<<" checks)\n";
    return 0;
}
