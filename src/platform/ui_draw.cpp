#include "ui_draw.hpp"

#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <string>

namespace pp::ui {
namespace {

constexpr float sizes[] = {15, 18, 23, 42, 150};
constexpr int fontCount = 5;
ImFont *fonts[2][fontCount] = {}; // 720p, 1080p
ImDrawList *list = nullptr;
float scale = 1;

ImFont *fontFor(Font font) {
    auto *found = fonts[scale > 1.25f][int(font)];
    return found ? found : ImGui::GetFont();
}
float pixels(Font font) { return std::round(sizes[int(font)] * scale); }
ImVec2 at(float x, float y) { return ImVec2(x * scale, y * scale); }
// Whole pixels keep text sharp.
ImVec2 textAt(float x, float y) { return ImVec2(std::round(x * scale), std::round(y * scale)); }

void draw(Font font, float x, float y, ImU32 color, const char *from, const char *to) {
    list->AddText(fontFor(font), pixels(font), textAt(x, y), color, from, to);
}

float measure(Font font, const char *from, const char *to, float maxWidth = 1e6f, const char **rest = nullptr) {
    return fontFor(font)->CalcTextSizeA(pixels(font), maxWidth * scale, 0, from, to, rest).x / scale;
}

// The pixels that the text really covers, from where it is drawn. Its advance
// and line height include uneven space, which shows in a small box.
struct Ink {
    float left = 1e6f, top = 1e6f, right = -1e6f, bottom = -1e6f;
};
Ink inkOf(Font font, const char *s) {
    const auto *face = fontFor(font);
    const float size = pixels(font) / face->FontSize;
    Ink ink;
    float x = 0;
    for (const char *end = s + std::char_traits<char>::length(s); s < end;) {
        unsigned c = 0;
        s += ImTextCharFromUtf8(&c, s, end);
        const auto *glyph = face->FindGlyph(ImWchar(c));
        if (!glyph) continue;
        if (glyph->Visible) {
            ink.left = std::min(ink.left, x + glyph->X0 * size);
            ink.right = std::max(ink.right, x + glyph->X1 * size);
            ink.top = std::min(ink.top, glyph->Y0 * size);
            ink.bottom = std::max(ink.bottom, glyph->Y1 * size);
        }
        x += glyph->AdvanceX * size;
    }
    return ink;
}

// A button in whole pixels, with the same space on both sides of its sign.
struct Key {
    float width, height;
    Ink ink; // unused for "+", which is drawn
};
// The + and - buttons, whose signs are drawn: the font's are too small.
bool isSign(const char *name) { return (name[0] == '+' || name[0] == '-') && !name[1]; }
Key keyFor(const char *name) {
    auto even = [](float outer, float inner) { return int(outer - inner) % 2 ? outer + 1 : outer; };
    Key key{0, std::round(22 * scale), inkOf(Font::Small, isSign(name) ? "H" : name)};
    const auto capital = inkOf(Font::Small, "H");
    key.height = even(key.height, std::round(capital.bottom - capital.top));
    const float ink = std::round(key.ink.right - key.ink.left);
    key.width = isSign(name) ? key.height : std::max(key.height, even(std::max(key.height, ink + std::round(14 * scale)), ink));
    return key;
}

// The part of the text that fits together with an ellipsis, and that ellipsis.
std::string shortened(Font font, const char *from, const char *to, float maxWidth) {
    if (maxWidth <= 0 || measure(font, from, to) <= maxWidth) return {from, to};
    const char *rest = from;
    measure(font, from, to, std::max(maxWidth - measure(font, "...", nullptr), 1.0f), &rest);
    while (rest > from && rest[-1] == ' ') --rest;
    return std::string(from, rest) + "...";
}

} // namespace

bool loadFonts(const std::string &directory) {
    // Latin, Vietnamese, Greek, Cyrillic, punctuation, currency
    static const ImWchar ranges[] = {0x0020, 0x024f, 0x0300, 0x0323, 0x0370, 0x045f, 0x1ea0, 0x1ef9,
                                     0x2010, 0x2026, 0x20ab, 0x20ac, 0x2122, 0x2122, 0};
    static const ImWchar symbols[] = {0x2190, 0x2193, 0x2605, 0x2605, 0x266a, 0x266b, 0};
    static const ImWchar numbers[] = {'0', '9', 0};
    auto *atlas = ImGui::GetIO().Fonts;
    const std::string bold = directory + "/bold.ttf", medium = directory + "/medium.ttf",
                      fallback = directory + "/fallback.ttf";
    for (int screen = 0; screen < 2; ++screen) {
        for (int i = 0; i < fontCount; ++i) {
            const float size = std::round(sizes[i] * (screen ? 1.5f : 1.0f));
            ImFontConfig config;
            config.OversampleH = 1;
            config.PixelSnapH = true;
            const bool digits = i == int(Font::Rank);
            auto *font = atlas->AddFontFromFileTTF((i < 2 ? medium : bold).c_str(), size, &config, digits ? numbers : ranges);
            if (!font) return false;
            fonts[screen][i] = font;
            if (digits) continue;
            config.MergeMode = true;
            atlas->AddFontFromFileTTF(fallback.c_str(), size, &config, ranges);
            if (i < 2) atlas->AddFontFromFileTTF(fallback.c_str(), size, &config, symbols);
        }
    }
    atlas->Flags |= ImFontAtlasFlags_NoPowerOfTwoHeight | ImFontAtlasFlags_NoMouseCursors;
    return atlas->Build();
}

ImU32 fade(ImU32 color, float alpha) {
    const auto a = ImU32(float(color >> IM_COL32_A_SHIFT) * std::clamp(alpha, 0.0f, 1.0f) + 0.5f);
    return (color & ~IM_COL32_A_MASK) | (a << IM_COL32_A_SHIFT);
}
float ease(float t) {
    t = 1 - std::clamp(t, 0.0f, 1.0f);
    return 1 - t * t * t;
}

void begin() {
    list = ImGui::GetBackgroundDrawList();
    scale = ImGui::GetIO().DisplaySize.y / height;
}
void clip(float x, float y, float w, float h) { list->PushClipRect(at(x, y), at(x + w, y + h), true); }
void unclip() { list->PopClipRect(); }
void cut(float &x, float &y, float &w, float &h) {
    const auto from = list->GetClipRectMin(), to = list->GetClipRectMax();
    const float right = std::min(x + w, to.x / scale), bottom = std::min(y + h, to.y / scale);
    x = std::max(x, from.x / scale);
    y = std::max(y, from.y / scale);
    w = right - x;
    h = bottom - y;
}

void rect(float x, float y, float w, float h, ImU32 color, float round) {
    list->AddRectFilled(at(x, y), at(x + w, y + h), color, round * scale);
}
void outline(float x, float y, float w, float h, ImU32 color, float thickness, float round) {
    list->AddRect(at(x, y), at(x + w, y + h), color, round * scale, 0, thickness * scale);
}
void circle(float x, float y, float radius, ImU32 color) { list->AddCircleFilled(at(x, y), radius * scale, color); }
void gradientX(float x, float y, float w, float h, ImU32 left, ImU32 right) {
    list->AddRectFilledMultiColor(at(x, y), at(x + w, y + h), left, right, right, left);
}
void gradientY(float x, float y, float w, float h, ImU32 top, ImU32 bottom) {
    list->AddRectFilledMultiColor(at(x, y), at(x + w, y + h), top, top, bottom, bottom);
}
void image(ImTextureID texture, float x, float y, float w, float h, float alpha, float round) {
    list->AddImageRounded(texture, at(x, y), at(x + w, y + h), ImVec2(0, 0), ImVec2(1, 1), fade(color::white, alpha),
                          round * scale);
}

float textWidth(Font font, const std::string &s) { return measure(font, s.data(), s.data() + s.size()); }
float lineHeight(Font font) { return sizes[int(font)] * 1.32f; }

float text(Font font, float x, float y, ImU32 color, const std::string &s, float maxWidth) {
    const auto shown = shortened(font, s.data(), s.data() + s.size(), maxWidth);
    draw(font, x, y, color, shown.data(), shown.data() + shown.size());
    return textWidth(font, shown);
}
void centered(Font font, float x, float y, ImU32 color, const std::string &s, float maxWidth) {
    const auto shown = shortened(font, s.data(), s.data() + s.size(), maxWidth);
    draw(font, x - textWidth(font, shown) / 2, y, color, shown.data(), shown.data() + shown.size());
}

float paragraph(Font font, float x, float y, float maxWidth, int maxLines, ImU32 color, const std::string &s,
                bool center) {
    std::string flat = s;
    std::replace_if(flat.begin(), flat.end(), [](char c) { return c == '\n' || c == '\r' || c == '\t'; }, ' ');
    const char *from = flat.data(), *end = from + flat.size();
    auto *face = fontFor(font);
    float used = 0;
    for (int i = 0; i < maxLines; ++i) {
        while (from < end && *from == ' ') ++from;
        if (from == end) break;
        const char *to = end;
        if (i + 1 < maxLines) {
            to = face->CalcWordWrapPositionA(pixels(font) / face->FontSize, from, end, maxWidth * scale);
            if (to == from) ++to;
        }
        const auto line = shortened(font, from, to, i + 1 < maxLines ? 0 : maxWidth);
        if (center) centered(font, x + maxWidth / 2, y + used, color, line);
        else text(font, x, y + used, color, line);
        used += lineHeight(font);
        from = to;
    }
    return used;
}

float middle(Font font, float y) {
    const auto capital = inkOf(font, "H");
    return y - (capital.top + capital.bottom) / 2 / scale;
}

float key(float x, float y, const char *name, float alpha) {
    const auto key = keyFor(name);
    const float left = std::round(x * scale), top = std::round(y * scale - key.height / 2);
    list->AddRectFilled(ImVec2(left, top), ImVec2(left + key.width, top + key.height),
                        fade(IM_COL32(236, 238, 244, 255), alpha), key.height / 2);
    const ImU32 color = fade(color::background, alpha);
    if (isSign(name)) {
        // Arms with the height's parity, so that they land on whole pixels
        const float odd = float(int(key.height) % 2), thick = 2 * std::round(scale) + odd,
                    reach = 2 * std::round(5 * scale) + odd;
        const float cx = left + key.width / 2, cy = top + key.height / 2;
        list->AddRectFilled(ImVec2(cx - reach / 2, cy - thick / 2), ImVec2(cx + reach / 2, cy + thick / 2), color);
        if (name[0] == '-') return key.width / scale;
        list->AddRectFilled(ImVec2(cx - thick / 2, cy - reach / 2), ImVec2(cx + thick / 2, cy - thick / 2), color);
        list->AddRectFilled(ImVec2(cx - thick / 2, cy + thick / 2), ImVec2(cx + thick / 2, cy + reach / 2), color);
    } else {
        const auto &ink = key.ink;
        list->AddText(fontFor(Font::Small), pixels(Font::Small),
                      ImVec2(std::round(left + (key.width - ink.right - ink.left) / 2),
                             std::round(top + (key.height - ink.bottom - ink.top) / 2)), color, name);
    }
    return key.width / scale;
}

std::vector<float> hints(const Hints &hints, float alpha) {
    std::vector<float> starts;
    float x = width - margin + 22;
    for (const auto &[name, label] : hints) x -= keyFor(name).width / scale + 7 + textWidth(Font::Small, label) + 22;
    for (const auto &[name, label] : hints) {
        starts.push_back(x);
        x += key(x, 692, name, alpha) + 7;
        x += text(Font::Small, x, middle(Font::Small, 692), fade(color::text, alpha), label) + 22;
    }
    starts.push_back(x);
    return starts;
}

void spinner(float x, float y, float radius, double now) {
    const float turn = float(std::fmod(now, 1.0)) * 6.2832f;
    list->AddCircle(at(x, y), radius * scale, fade(color::white, 0.18f), 0, 4 * scale);
    list->PathArcTo(at(x, y), radius * scale, turn, turn + 1.6f, 24);
    list->PathStroke(color::white, 0, 4 * scale);
}

namespace {
// A triangle with rounded corners, pointing right (direction 1) or left (-1),
// whose tip is at x. The colour runs from `back` to `front`.
void playTriangle(float x, float y, float size, float direction, ImU32 back, ImU32 front) {
    const float round = size * 0.11f;
    const ImVec2 corners[3] = {{x - direction * size * 0.9f, y - size * 0.62f},
                               {x, y},
                               {x - direction * size * 0.9f, y + size * 0.62f}};
    const int first = list->VtxBuffer.Size;
    for (int i = 0; i < 3; ++i) {
        const auto &corner = corners[i], &before = corners[(i + 2) % 3], &after = corners[(i + 1) % 3];
        auto towards = [&](const ImVec2 &other) {
            const float dx = other.x - corner.x, dy = other.y - corner.y, length = std::sqrt(dx * dx + dy * dy);
            const float cut = i == 1 ? round * 0.9f : round * 1.5f;
            return at(corner.x + dx / length * cut, corner.y + dy / length * cut);
        };
        list->PathLineTo(towards(before));
        list->PathBezierQuadraticCurveTo(at(corner.x, corner.y), towards(after), 8);
    }
    list->PathFillConvex(front);
    ImGui::ShadeVertsLinearColorGradientKeepAlpha(list, first, list->VtxBuffer.Size, at(corners[0].x, y), at(x, y), back,
                                                  front);
}
} // namespace

void listSign(float x, float y, float size, bool listed, ImU32 color) {
    const float w = size * 0.4f, h = size * 0.6f;
    const ImVec2 left[] = {at(x - w, y - h), at(x, y - h), at(x, y + h * 0.4f), at(x - w, y + h)};
    const ImVec2 right[] = {at(x, y - h), at(x + w, y - h), at(x + w, y + h), at(x, y + h * 0.4f)};
    if (listed) { // in two halves, since the whole is not convex
        list->AddConvexPolyFilled(left, 4, color);
        list->AddConvexPolyFilled(right, 4, color);
    }
    const ImVec2 all[] = {left[0], right[1], right[2], left[2], left[3]};
    list->AddPolyline(all, 5, color, ImDrawFlags_Closed, 2.5f * scale);
}
void playSign(float x, float y, float size, ImU32 color) { playTriangle(x + size * 0.5f, y, size, 1, color, color); }

void logo(float x, float y, float size, float progress, float alpha) {
    const float in = ease(progress / 0.55f), away = (1 - in) * size * 3.2f, overlap = size * 0.16f;
    // The impact: a ring that grows and fades
    const float ring = std::clamp((progress - 0.42f) / 0.5f, 0.0f, 1.0f);
    if (ring > 0 && ring < 1)
        list->AddCircle(at(x, y), (0.2f + ease(ring) * 1.5f) * size * scale, fade(color::white, (1 - ring) * 0.5f * alpha),
                        0, (1 - ring) * size * 0.08f * scale);
    const float a = alpha * std::min(1.0f, progress * 4);
    playTriangle(x + overlap - away, y, size, 1, fade(IM_COL32(255, 138, 92, 255), a), fade(color::coral, a));
    playTriangle(x - overlap + away, y, size, -1, fade(IM_COL32(74, 134, 255, 255), a * 0.88f),
                 fade(color::violet, a * 0.88f));
}

} // namespace pp::ui
