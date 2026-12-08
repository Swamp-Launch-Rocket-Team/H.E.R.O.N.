#pragma once
// rocket_view.h: the 3D rocket panel.
// Draws Will Huff's rocket models (resources/models, from his RocketVisualizer) into a render
// texture, which display.cpp shows inside an ImGui panel. The orbit camera is adapted from his
// OrbitCamera; it takes mouse input only while the panel is hovered.
//
// Frames (same as Will's visualizer): world = NWU (x north, y west, z up);
// body = the model's own axes, nose along +Z. The quaternion passed to Render() is body -> world.
// World units are metres: the model is 2.4 m long (24 units x MODEL_SCALE) with its tail at the
// origin, and the scene (RocketScene) puts it where it really is over the site's map, x/y from the
// map origin (the ground track's) and z above the pad. The camera orbits the rocket and follows it.
//
// Use, once per frame:
//   inside the panel's ImGui window:   rocket_view.Draw();      (shows the image, reads the mouse)
//   after the panels, before BeginDrawing():   rocket_view.Render(q, scene);
#include "raylib.h"
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"   // raymath's "= { 0 }" initializers
#include "raymath.h"
#include "rlgl.h"
#pragma GCC diagnostic pop
#include "imgui.h"
#include "rlImGui.h"
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

// What's around the rocket, in the world frame above (metres; x north, y west, z up).
struct RocketScene {
    Vector3 rocket{};                              // where the rocket's tail is
    const std::vector<Vector3>* trail = nullptr;   // flight path so far
    unsigned int map_tex = 0;                      // the ground-track map texture; 0: none (grid instead)
    Vector3 map_nw{}, map_ne{}, map_se{}, map_sw{}; // its corners, on the ground (z = 0)
    bool have_pad = false;  Vector3 pad{};
    bool have_gs = false;   Vector3 gs{};          // the ground station (receiver)
};

class RocketView {
public:
    // Loads the body and four fins. Call after InitWindow. False if any file is missing.
    bool Load(const std::string& dir = "resources/models") {
        static const char* files[MODEL_COUNT] = {
            "Rocket_Body.glb", "Rocket_Fin_Top.glb", "Rocket_Fin_Bottom.glb",
            "Rocket_Fin_Left.glb", "Rocket_Fin_Right.glb" };
        for (int i = 0; i < MODEL_COUNT; i++) {
            std::string path = dir + "/" + files[i];
            if (!FileExists(path.c_str())) {
                std::fprintf(stderr, "rocket model missing: %s\n", path.c_str());
                Unload();
                return false;
            }
            models[i] = LoadModel(path.c_str());
            loaded = i + 1;
        }
        cam.up = Vector3{ 0.0f, 0.0f, 1.0f };
        cam.fovy = 45.0f;
        cam.projection = CAMERA_PERSPECTIVE;
        return true;
    }

    // Call before CloseWindow.
    void Unload() {
        for (int i = 0; i < loaded; i++) UnloadModel(models[i]);
        loaded = 0;
        if (target.id != 0) UnloadRenderTexture(target);
        target = RenderTexture2D{};
    }

    // Shows the last render, sized to fill the rest of the current ImGui window.
    void Draw() {
        ImVec2 avail = ImGui::GetContentRegionAvail();
        want_w = (int)avail.x;
        want_h = (int)avail.y;
        if (loaded == MODEL_COUNT && target.id != 0 && target.texture.width == want_w && target.texture.height == want_h) {
            rlImGuiImageRenderTexture(&target);
            hovered = ImGui::IsItemHovered();
        } else {
            ImGui::Dummy(avail);   // first frame, a resize, or no models: nothing to show yet
            hovered = false;
            if (loaded != MODEL_COUNT) ImGui::SetCursorPos(ImVec2(8, 30)), ImGui::TextUnformatted("Rocket models not loaded");
        }
    }

    // Draws the scene into the texture for orientation q. Call outside BeginDrawing/EndDrawing.
    void Render(Quaternion q, const RocketScene& scene) {
        if (loaded != MODEL_COUNT || want_w < 8 || want_h < 8) return;
        if (target.id == 0 || target.texture.width != want_w || target.texture.height != want_h) {
            if (target.id != 0) UnloadRenderTexture(target);
            target = LoadRenderTexture(want_w, want_h);
        }
        // Orbit the middle of the rocket, wherever it is
        Vector3 middle = Vector3Add(scene.rocket, Vector3RotateByQuaternion(Vector3{ 0, 0, ROCKET_LENGTH_M / 2 }, q));
        update_camera(hovered, middle);

        Matrix transform = MatrixMultiply(MatrixScale(MODEL_SCALE, MODEL_SCALE, MODEL_SCALE), QuaternionToMatrix(q));
        for (int i = 0; i < MODEL_COUNT; i++) models[i].transform = transform;

        // The map is 8 km across and the camera can be kilometres out: draw further than raylib's
        // default 4 km. Near stays small enough for the camera right next to the rocket.
        double old_near = rlGetCullDistanceNear(), old_far = rlGetCullDistanceFar();
        rlSetClipPlanes(0.1, 30000.0);
        BeginTextureMode(target);
            ClearBackground(Color{ 20, 20, 20, 255 });
            DrawRectangleGradientV(0, 0, want_w, want_h, Color{ 38, 66, 112, 255 }, Color{ 150, 178, 205, 255 });   // sky
            BeginMode3D(cam);
                // Ground to the horizon first, behind everything (no depth), so the map never fights it
                rlDisableDepthTest();
                draw_quad(Vector3{ cam.position.x + 20000, cam.position.y + 20000, 0 }, Vector3{ cam.position.x - 20000, cam.position.y + 20000, 0 },
                          Vector3{ cam.position.x - 20000, cam.position.y - 20000, 0 }, Vector3{ cam.position.x + 20000, cam.position.y - 20000, 0 },
                          0, Color{ 74, 82, 62, 255 });
                rlDrawRenderBatchActive();
                rlEnableDepthTest();
                if (scene.map_tex != 0) draw_quad(scene.map_nw, scene.map_sw, scene.map_se, scene.map_ne, scene.map_tex, WHITE);
                else draw_ground_grid(20, 10.0f);
                // Pad: a red disc on the ground (a pole would hide the rocket standing on it)
                if (scene.have_pad) DrawCylinderEx(scene.pad, Vector3Add(scene.pad, Vector3{ 0, 0, 0.05f }), 1.5f, 1.5f, 24, Color{ 230, 60, 60, 255 });
                if (scene.have_gs) DrawCube(Vector3Add(scene.gs, Vector3{ 0, 0, 0.6f }), 1.2f, 1.2f, 1.2f, Color{ 70, 200, 110, 255 });
                if (scene.trail) {
                    const std::vector<Vector3>& t = *scene.trail;
                    for (size_t i = 1; i < t.size(); i++) DrawLine3D(t[i - 1], t[i], Color{ 255, 160, 40, 255 });
                    if (!t.empty()) DrawLine3D(t.back(), scene.rocket, Color{ 255, 160, 40, 255 });
                }
                // Height line straight down to the ground, once it's off the pad
                if (scene.rocket.z > 3) DrawLine3D(scene.rocket, Vector3{ scene.rocket.x, scene.rocket.y, 0 }, Fade(WHITE, 0.5f));
                for (int i = 0; i < MODEL_COUNT; i++) DrawModel(models[i], scene.rocket, 1.0f, WHITE);
                // Body axes drawn on top of the model (x red, y green, nose blue)
                rlDrawRenderBatchActive();
                rlDisableDepthTest();
                draw_axes(scene.rocket, q, 3.0f, true);
                rlDrawRenderBatchActive();
                rlEnableDepthTest();
            EndMode3D();
            // Compass on the horizon, 3 km out from the rocket, every 45 degrees (the view is about
            // 45 degrees wide, so one is nearly always in sight)
            const char* compass[8] = { "N", "NW", "W", "SW", "S", "SE", "E", "NE" };   // anticlockwise from north
            Vector3 forward = Vector3Subtract(cam.target, cam.position);
            for (int i = 0; i < 8; i++) {
                float a = i * PI / 4;   // from north (x) towards west (y)
                Vector3 p = { scene.rocket.x + std::cos(a) * 3000, scene.rocket.y + std::sin(a) * 3000, 0 };
                if (Vector3DotProduct(Vector3Subtract(p, cam.position), forward) <= 0) continue;   // behind the camera
                Vector2 s = GetWorldToScreenEx(p, cam, want_w, want_h);
                int size = (i % 2 == 0) ? 20 : 14;
                int x = (int)s.x - MeasureText(compass[i], size) / 2, y = (int)s.y - size / 2;
                DrawText(compass[i], x + 1, y + 1, size, BLACK);
                DrawText(compass[i], x, y, size, WHITE);
            }
            DrawText(TextFormat("%.0f m above pad", scene.rocket.z), 8, 8, 20, WHITE);
            DrawText("orange: flight path   red disc: pad   green: ground station", 8, want_h - 18, 10, Fade(WHITE, 0.8f));
        EndTextureMode();
        rlSetClipPlanes(old_near, old_far);
    }

private:
    static constexpr int MODEL_COUNT = 5;
    static constexpr float MODEL_SCALE = 0.1f;   // Will's scale: model units are 10 cm, so 1 world unit = 1 m
    static constexpr float ROCKET_LENGTH_M = 2.4f; // the body model is 24 units long

    Model models[MODEL_COUNT] = {};
    int loaded = 0;
    RenderTexture2D target = {};
    int want_w = 0, want_h = 0;
    bool hovered = false;

    Camera3D cam = {};
    float distance = 12.0f;     // m from the rocket
    float angle_x = 0.785398f;  // azimuth, rad
    float angle_y = 0.2f;       // elevation, rad: low enough to see the horizon behind the rocket

    // Orbit around `around`: drag with either mouse button, zoom with the wheel. Input only while hovered.
    void update_camera(bool take_input, Vector3 around) {
        cam.target = around;
        if (take_input) {
            if (IsMouseButtonDown(MOUSE_BUTTON_LEFT) || IsMouseButtonDown(MOUSE_BUTTON_RIGHT)) {
                Vector2 d = GetMouseDelta();
                angle_x -= d.x * 0.005f;
                angle_y += d.y * 0.005f;
                if (angle_y > 1.57f) angle_y = 1.57f;
                if (angle_y < -1.57f) angle_y = -1.57f;
            }
            // Each wheel step 15% closer or further: from right next to the rocket out to the whole flight
            distance *= std::pow(0.85f, GetMouseWheelMove());
            distance = Clamp(distance, 2.0f, 6000.0f);
        }
        float c = std::cos(angle_y);
        cam.position.x = cam.target.x + distance * c * std::cos(angle_x);
        cam.position.y = cam.target.y + distance * c * std::sin(angle_x);
        cam.position.z = cam.target.z + distance * std::sin(angle_y);
    }

    static void draw_ground_grid(int slices, float spacing) {
        const float half = (float)slices * spacing * 0.5f;
        const Color color = Fade(LIGHTGRAY, 0.35f);
        for (int i = 0; i <= slices; i++) {
            const float o = -half + (float)i * spacing;
            DrawLine3D(Vector3{ o, -half, 0.0f }, Vector3{ o, half, 0.0f }, color);
            DrawLine3D(Vector3{ -half, o, 0.0f }, Vector3{ half, o, 0.0f }, color);
        }
    }

    // A flat quad (corners anticlockwise seen from above), textured or plain. For the texture,
    // a is its top-left corner (the image's first row is north).
    static void draw_quad(Vector3 a, Vector3 b, Vector3 c, Vector3 d, unsigned int tex, Color color) {
        rlSetTexture(tex);
        rlBegin(RL_QUADS);
            rlColor4ub(color.r, color.g, color.b, color.a);
            rlNormal3f(0, 0, 1);
            rlTexCoord2f(0, 0); rlVertex3f(a.x, a.y, a.z);
            rlTexCoord2f(0, 1); rlVertex3f(b.x, b.y, b.z);
            rlTexCoord2f(1, 1); rlVertex3f(c.x, c.y, c.z);
            rlTexCoord2f(1, 0); rlVertex3f(d.x, d.y, d.z);
        rlEnd();
        rlSetTexture(0);
    }

    static void draw_axes(Vector3 p, Quaternion q, float len, bool include_z) {
        Matrix m = QuaternionToMatrix(q);
        Vector3 x = { m.m0, m.m1, m.m2 }, y = { m.m4, m.m5, m.m6 }, z = { m.m8, m.m9, m.m10 };
        DrawLine3D(p, Vector3Add(p, Vector3Scale(x, len)), RED);
        DrawLine3D(p, Vector3Add(p, Vector3Scale(y, len)), GREEN);
        if (include_z) DrawLine3D(p, Vector3Add(p, Vector3Scale(z, len)), BLUE);
    }
};
