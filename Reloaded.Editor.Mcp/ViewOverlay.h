#pragma once
// Geometric events drawn onto a viewport screenshot (view_screenshot overlay
// ["ges"]). view.screenshot reports the camera it drew from ({location,
// rotation, mode, FovAngle, OrthoZoom}) and the picture's size; this projects
// each GE's points as the editor projects its viewports: Unreal's left-handed
// world, Z up, rotations in 65536 units a turn; a perspective view's FovAngle
// spans the picture's width (square pixels); the top view (mode 13) looks
// straight down with world X to the right and world Y down the picture, and
// shows OrthoZoom / 15 world units across whatever the window's size (UE2's
// FSceneNode: OrthoZoom / (SizeX * 15) units a pixel), so scaling the picture
// changes nothing. Lines and labels go through PlanRender.h's Canvas, the PNG
// through ImageCodec.h. Engine-free and Windows-free; tests/ViewOverlayTests.cpp.
#include "GeometricEventModel.h"
#include "PlanRender.h"
#include <map>
#include <optional>
#include <utility>

namespace Mcp::Overlay
{
    using Json = Workflow::Json;
    using Vector = Workflow::Vector;
    constexpr double kPi = 3.14159265358979323846;
    constexpr double kTurn = 65536;      // rotator units a turn
    constexpr double kOrthoWidth = 15;   // a top view is OrthoZoom / 15 units wide
    constexpr double kNear = 4;          // a perspective view draws nothing nearer
    constexpr int kTopMode = 13;         // REN_OrthXY, LevelSnapshot.cpp's top view

    struct Camera
    {
        Vector location{};
        Vector forward{1, 0, 0}, right{0, 1, 0}, up{0, 0, 1};
        bool top = false;
        double fov = 90, zoom = 10000;
        int width = 0, height = 0;
    };
    struct Pixel { double x = 0, y = 0; };

    inline double Dot(const Vector& a, const Vector& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
    // The view axes of a rotator [pitch, yaw, roll], as FRotationMatrix's rows:
    // forward (X), right (Y) and up (Z).
    inline void Aim(Camera& c, double pitch, double yaw, double roll)
    {
        const double p = pitch * 2 * kPi / kTurn, y = yaw * 2 * kPi / kTurn, r = roll * 2 * kPi / kTurn;
        const double sp = std::sin(p), cp = std::cos(p), sy = std::sin(y), cy = std::cos(y), sr = std::sin(r), cr = std::cos(r);
        c.forward = {cp * cy, cp * sy, sp};
        c.right = {sr * sp * cy - cr * sy, sr * sp * sy + cr * cy, -sr * cp};
        c.up = {-(cr * sp * cy + sr * sy), cy * sr - cr * sp * sy, cr * cp};
    }
    // The camera of a view.screenshot reply: {width, height, viewport, camera}.
    inline Camera ReadCamera(const Json& shot)
    {
        if (!shot.is_object() || !shot.contains("camera") || !shot.at("camera").is_object())
            throw std::runtime_error("The editor did not report the screenshot's camera (its RE+ is older than this server), so nothing can be drawn on the picture.");
        const auto& j = shot.at("camera");
        Camera c;
        c.location = Ge::Point(j.value("location", Json()), "The camera's location");
        const auto rotation = j.value("rotation", Json::array({0, 0, 0}));
        if (!rotation.is_array() || rotation.size() != 3 || !rotation[0].is_number() || !rotation[1].is_number() || !rotation[2].is_number())
            throw std::runtime_error("The camera's rotation is [pitch, yaw, roll].");
        Aim(c, rotation[0].get<double>(), rotation[1].get<double>(), rotation[2].get<double>());
        c.top = j.value("mode", 0) == kTopMode;
        c.fov = j.value("FovAngle", 90.0);
        c.zoom = j.value("OrthoZoom", 10000.0);
        c.width = shot.value("width", 0);
        c.height = shot.value("height", 0);
        if (c.width <= 0 || c.height <= 0) throw std::runtime_error("The screenshot has no size.");
        if (!(c.fov > 1 && c.fov < 179) || !(c.zoom > 0) || !std::isfinite(c.zoom)) throw std::runtime_error("The camera's FovAngle or OrthoZoom is out of range.");
        return c;
    }

    // Where a world point is on the picture (x right, y down, in pixels), or
    // nothing when it is behind a perspective camera's near plane.
    inline std::optional<Pixel> Project(const Camera& c, const Vector& p)
    {
        if (c.top)
        {
            const double scale = kOrthoWidth * c.width / c.zoom; // pixels a unit
            return Pixel{c.width / 2.0 + (p[0] - c.location[0]) * scale, c.height / 2.0 + (p[1] - c.location[1]) * scale};
        }
        const Vector d{p[0] - c.location[0], p[1] - c.location[1], p[2] - c.location[2]};
        const double depth = Dot(d, c.forward);
        if (!(depth >= kNear)) return std::nullopt;
        const double focal = c.width / 2.0 / std::tan(c.fov * kPi / 360);
        return Pixel{c.width / 2.0 + Dot(d, c.right) / depth * focal, c.height / 2.0 - Dot(d, c.up) / depth * focal};
    }
    // The part of a world segment the picture shows: cut at a perspective
    // camera's near plane, then to the picture and margin pixels around it.
    inline std::optional<std::pair<Pixel, Pixel>> Segment(const Camera& c, Vector a, Vector b, double margin = 2)
    {
        if (!c.top)
        {
            auto depth = [&](const Vector& p) { return Dot({p[0] - c.location[0], p[1] - c.location[1], p[2] - c.location[2]}, c.forward); };
            const double da = depth(a), db = depth(b), plane = kNear + 1e-3;
            if (da < plane && db < plane) return std::nullopt;
            if (da < plane || db < plane)
            {
                const double t = (plane - da) / (db - da);
                const Vector cut{a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t, a[2] + (b[2] - a[2]) * t};
                (da < plane ? a : b) = cut;
            }
        }
        const auto pa = Project(c, a), pb = Project(c, b);
        if (!pa || !pb) return std::nullopt;
        // Liang-Barsky against the picture.
        const double dx = pb->x - pa->x, dy = pb->y - pa->y;
        const double p[4] = {-dx, dx, -dy, dy};
        const double q[4] = {pa->x + margin, c.width + margin - pa->x, pa->y + margin, c.height + margin - pa->y};
        double from = 0, to = 1;
        for (int i = 0; i < 4; ++i)
        {
            if (std::abs(p[i]) < 1e-12)
            {
                if (q[i] < 0) return std::nullopt;
                continue;
            }
            const double t = q[i] / p[i];
            if (p[i] < 0) from = std::max(from, t);
            else to = std::min(to, t);
            if (from > to) return std::nullopt;
        }
        return std::make_pair(Pixel{pa->x + dx * from, pa->y + dy * from}, Pixel{pa->x + dx * to, pa->y + dy * to});
    }

    // A colour per kind, bright on a dark viewport; others grey.
    inline Render::Colour KindColour(const std::string& command)
    {
        static const std::map<std::string, Render::Colour> colours = {
            {"LG", {255, 214, 0}}, {"HOH", {255, 140, 0}}, {"PIPE", {0, 210, 255}}, {"LADDER", {60, 225, 90}},
            {"ZL", {255, 70, 220}}, {"FENCE", {255, 70, 70}}, {"POLE", {175, 175, 255}}};
        const auto found = colours.find(command);
        return found == colours.end() ? Render::Colour{200, 200, 200} : found->second;
    }

    // Draws each GE (ge.scan's {index, kind, points}, or any {kind, points}):
    // its line between the first two points, a pipe's or ladder's foot joined
    // to its side point, and a label "<kind> <index>" by the line's middle.
    // Returns {drawn, offscreen, unreadable}.
    inline Json DrawGes(Image::Rgba& image, const Camera& camera, const Json& ges)
    {
        Render::Canvas canvas(1, 1, Render::Colour{});
        canvas.image = std::move(image);
        const int scale = canvas.Width() >= 1500 ? 2 : 1;
        struct Label { Pixel at; std::string text; Render::Colour colour; };
        std::vector<Label> labels;
        size_t drawn = 0, offscreen = 0, unreadable = 0;
        auto stroke = [&](const std::pair<Pixel, Pixel>& line, Render::Colour colour, double width)
        {
            canvas.Line(line.first.x, line.first.y, line.second.x, line.second.y, Render::Colour{0, 0, 0, 150}, width + 2);
            canvas.Line(line.first.x, line.first.y, line.second.x, line.second.y, colour, width);
        };
        static const Json none = Json::array();
        for (const auto& ge : ges.is_array() ? ges : none)
        {
            std::vector<Vector> points;
            try
            {
                for (const auto& point : ge.at("points")) points.push_back(Ge::Point(point, "A GE point"));
            }
            catch (const std::exception&) { ++unreadable; continue; }
            if (points.size() < 2) { ++unreadable; continue; }
            const auto word = ge.value("kind", std::string());
            const auto* kind = Ge::Find(word);
            std::string name = kind ? kind->spec : word;
            for (auto& ch : name) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            const auto colour = KindColour(kind ? kind->command : word);
            const auto line = Segment(camera, points[0], points[1]);
            const auto side = points.size() >= 3 ? Segment(camera, points[0], points[2]) : std::nullopt;
            if (!line && !side) { ++offscreen; continue; }
            if (side) stroke(*side, colour, 2);
            if (line)
            {
                stroke(*line, colour, 3 * scale);
                for (const auto& end : {line->first, line->second}) canvas.FillCircle(end.x, end.y, 2.5 * scale, colour);
            }
            const auto& shown = line ? *line : *side;
            if (ge.contains("index") && ge.at("index").is_number_unsigned()) name += " " + std::to_string(ge.at("index").get<size_t>());
            labels.push_back({{(shown.first.x + shown.second.x) / 2, (shown.first.y + shown.second.y) / 2}, name, colour});
            ++drawn;
        }
        // The labels over every line.
        for (const auto& label : labels)
        {
            const int w = Render::Canvas::TextWidth(label.text, scale), h = Render::Canvas::TextHeight(scale);
            const int x = std::clamp(static_cast<int>(std::lround(label.at.x)) + 4, 1, std::max(1, canvas.Width() - w - 2));
            const int y = std::clamp(static_cast<int>(std::lround(label.at.y)) - h - 3, 1, std::max(1, canvas.Height() - h - 2));
            canvas.Text(x, y, label.text, label.colour, scale, Render::Colour{0, 0, 0});
        }
        image = std::move(canvas.image);
        return {{"drawn", drawn}, {"offscreen", offscreen}, {"unreadable", unreadable}};
    }
    // view.screenshot's PNG with the GEs drawn on it; stats gets DrawGes's
    // counts. The picture's own size is what the camera projects onto.
    inline std::string DrawGesPng(const std::string& png, const Json& shot, const Json& ges, Json& stats)
    {
        auto camera = ReadCamera(shot);
        auto image = Image::DecodePng(png);
        camera.width = image.width;
        camera.height = image.height;
        stats = DrawGes(image, camera, ges);
        return Image::EncodePng(image);
    }
}
