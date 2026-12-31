// Drawing for the UI: everything is measured on a 1280x720 canvas, which is
// scaled to the screen, and drawn with ImGui's draw list alone.
#pragma once
#include <imgui.h>

#include <string>
#include <utility>
#include <vector>

namespace pp::ui {

enum class Font { Small, Body, Title, Huge, Rank }; // Rank has digits only

// Rasterizes the fonts in `directory` at their exact size for 720p and 1080p.
bool loadFonts(const std::string &directory);

constexpr float width = 1280, height = 720, margin = 56;
constexpr float shelfHeight = 304; // heading, posters, titles

namespace color {
constexpr ImU32 background = IM_COL32(11, 12, 18, 255), panel = IM_COL32(28, 30, 41, 255),
                raised = IM_COL32(48, 51, 67, 255), white = IM_COL32(255, 255, 255, 255),
                text = IM_COL32(224, 226, 234, 255), dim = IM_COL32(150, 154, 170, 255),
                coral = IM_COL32(255, 82, 92, 255), violet = IM_COL32(122, 92, 255, 255),
                gold = IM_COL32(255, 200, 87, 255), bad = IM_COL32(255, 140, 128, 255);
}
ImU32 fade(ImU32 color, float alpha); // multiplies the alpha
float ease(float t);                  // 0..1, clamped, slowing down at the end

void begin(); // once a frame, before anything below
void clip(float x, float y, float w, float h);
void unclip();
// Cuts a rectangle down to what clip() shows. Its size may become negative.
void cut(float &x, float &y, float &w, float &h);

void rect(float x, float y, float w, float h, ImU32 color, float round = 0);
void outline(float x, float y, float w, float h, ImU32 color, float thickness, float round = 0);
void circle(float x, float y, float radius, ImU32 color);
void gradientX(float x, float y, float w, float h, ImU32 left, ImU32 right);
void gradientY(float x, float y, float w, float h, ImU32 top, ImU32 bottom);
void image(ImTextureID texture, float x, float y, float w, float h, float alpha = 1, float round = 0);

// Server text is drawn as it is, never used as a format string.
float textWidth(Font font, const std::string &s);
float lineHeight(Font font);
// The y for text whose capitals are centred on the line y.
float middle(Font font, float y);
// One line, cut with "..." at maxWidth. Returns its width.
float text(Font font, float x, float y, ImU32 color, const std::string &s, float maxWidth = 0);
void centered(Font font, float x, float y, ImU32 color, const std::string &s, float maxWidth = 0);
// Wrapped. Returns the height used.
float paragraph(Font font, float x, float y, float maxWidth, int maxLines, ImU32 color, const std::string &s,
                bool center = false);

// A controller button, such as "A" or "L", centred on the line y. Returns its width.
float key(float x, float y, const char *name, float alpha = 1);
using Hints = std::vector<std::pair<const char *, const char *>>;
// At the bottom right. Returns where each one starts, and where the last ends.
std::vector<float> hints(const Hints &hints, float alpha = 1);

void spinner(float x, float y, float radius, double now);
void playSign(float x, float y, float size, ImU32 color);
void listSign(float x, float y, float size, bool listed, ImU32 color); // a bookmark, filled when listed
// Two play triangles that meet in an X. `progress` 0..1 flies them in.
void logo(float x, float y, float size, float progress, float alpha = 1);

} // namespace pp::ui
