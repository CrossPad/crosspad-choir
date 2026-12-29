// SPDX-License-Identifier: GPL-3.0-or-later
#include "ChoirUi.hpp"

#include "ChoirHarmony.hpp"

#include "crosspad-gui/components/touch_gesture.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace choir {

namespace {

constexpr int W = 320, H = 240;
constexpr int kTopH = 44;              // the line of text; the stage starts under it
constexpr uint32_t kBack = 0x0D0A14;
constexpr uint32_t kInk = 0xF3ECE2;
constexpr uint32_t kDim = 0x8C8298;
constexpr uint32_t kShowMs = 1800;

struct Shape { float w, h; };
/// How wide and how tall each vowel's mouth is, u o a e i.
constexpr Shape kShape[kVowels] = {{0.36f, 0.40f}, {0.52f, 0.70f}, {0.74f, 1.0f}, {0.92f, 0.58f}, {1.0f, 0.30f}};
/// SIZE in the picture: children's mouths are small.
constexpr float kGrown[kSizes] = {0.70f, 0.78f, 0.90f, 1.0f, 1.05f, 1.14f};
constexpr Shape kClosed = {0.60f, 0.0f};
constexpr uint32_t kColor[kVowels] = {0x4F7BFF, 0xA05CFF, 0xFF4F64, 0xFFA630, 0xD4F04A};

/// A mouth as last drawn, in whole pixels: nothing moves, nothing is redrawn.
struct Pose {
    int16_t x = 0, y = 0, w = 0, h = 0;
    uint32_t lip = 0;
    uint8_t teeth = 0, glow = 0;
    bool operator==(const Pose& o) const
    {
        return x == o.x && y == o.y && w == o.w && h == o.h && lip == o.lip && teeth == o.teeth && glow == o.glow;
    }
};

struct Ui {
    lv_obj_t *root = nullptr, *stage = nullptr, *mid = nullptr, *left = nullptr, *right = nullptr, *hint = nullptr;
    lv_obj_t* letter[kVowels] = {};
    lv_obj_t *bar = nullptr, *fill = nullptr;
    UiEvents ev{};
    Pose pose[kGroups];
    float rise[kGroups] = {}, open[kGroups] = {}, hop[kGroups] = {};
    uint16_t hits[kGroups] = {};
    uint32_t shownAt = 0, frame = 0;
    bool showing = false;
};
Ui U;

float clampf(float v, float a, float b) { return v < a ? a : v > b ? b : v; }

lv_obj_t* label(lv_obj_t* p, const lv_font_t* f, uint32_t c)
{
    lv_obj_t* l = lv_label_create(p);
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(c), 0);
    lv_label_set_text(l, "");
    return l;
}
void text(lv_obj_t* l, const char* t)
{
    if (std::strcmp(lv_label_get_text(l), t) != 0) lv_label_set_text(l, t);
}
void show(lv_obj_t* o, bool on)
{
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN) != on) return;
    if (on) lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
}

bool big(int i) { return i < kParts; }
int lipOf(int i) { return big(i) ? 6 : 3; }

lv_area_t headArea(int i, const Pose& p)
{
    const int m = lipOf(i) + 6;
    lv_area_t a;
    a.x1 = p.x - p.w / 2 - m;
    a.x2 = p.x + p.w / 2 + m;
    a.y1 = p.y - p.h / 2 - m;
    a.y2 = p.y + p.h / 2 + m;
    return a;
}

void pill(lv_layer_t* L, int ox, int oy, int x, int y, int w, int h, uint32_t c, lv_opa_t opa = LV_OPA_COVER)
{
    if (w <= 0 || h <= 0) return;
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.radius = LV_RADIUS_CIRCLE;
    d.bg_color = lv_color_hex(c);
    d.bg_opa = opa;
    const lv_area_t a = {ox + x - w / 2, oy + y - h / 2, ox + x - w / 2 + w - 1, oy + y - h / 2 + h - 1};
    lv_draw_rect(L, &d, &a);
}

void stageDraw(lv_event_t* e)
{
    lv_layer_t* L = lv_event_get_layer(e);
    lv_area_t o;
    lv_obj_get_coords((lv_obj_t*)lv_event_get_target(e), &o);
    const int ox = o.x1, oy = o.y1;
    static constexpr uint8_t order[kGroups] = {4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 0, 1, 2, 3};
    for (const int i : order) {
        const Pose& p = U.pose[i];
        const int lip = lipOf(i), sw = big(i) ? 8 : 3;
        lv_draw_rect_dsc_t s;
        lv_draw_rect_dsc_init(&s);
        s.bg_color = lv_color_hex(scaleColor(p.lip, big(i) ? 0.42f : 0.34f));
        const lv_area_t sa = {ox + p.x - sw / 2, oy + p.y, ox + p.x - sw / 2 + sw - 1, oy + H - 1};
        lv_draw_rect(L, &s, &sa);
        const int w = p.w + 2 * lip, h = p.h + 2 * lip;
        const uint32_t dark = scaleColor(p.lip, 0.72f);
        if (p.glow) pill(L, ox, oy, p.x, p.y, w + 8, h + 8, p.lip, p.glow);
        /* The upper lip: the ring's darker half with two bows on top. The
         * lower one: fuller, lit from above. */
        pill(L, ox, oy, p.x, p.y, w, h, dark);
        if (big(i)) {
            const int bw = w * 42 / 100, by = p.y - h / 2 + 4;
            pill(L, ox, oy, p.x - w * 17 / 100, by, bw, 12, dark);
            pill(L, ox, oy, p.x + w * 17 / 100, by, bw, 12, dark);
        }
        const int lh = std::max(lip * 2, h * 55 / 100);
        pill(L, ox, oy, p.x, p.y + h / 2 - lh / 2 + (big(i) ? 2 : 1), w * 88 / 100, lh, p.lip);
        if (p.h < 2) {                                 // closed: the line between the lips
            pill(L, ox, oy, p.x, p.y, w * 84 / 100, big(i) ? 3 : 1, scaleColor(p.lip, 0.28f));
            continue;
        }
        pill(L, ox, oy, p.x, p.y, p.w, p.h, 0x1C0712);
        if (p.h > (big(i) ? 14 : 9)) {                 // the tongue lies low
            const int th = p.h * 34 / 100;
            pill(L, ox, oy, p.x, p.y + p.h / 2 - th / 2 - 1, p.w * 62 / 100, th, 0x9C3350);
        }
        if (p.teeth && p.h > 5) {
            const int th = big(i) ? 5 : 2;
            pill(L, ox, oy, p.x, p.y - p.h / 2 + th / 2 + 1, p.w * 64 / 100, th, 0xF3ECE2, p.teeth);
        }
        if (big(i)) pill(L, ox, oy, p.x - w / 8, p.y + h / 2 - 1, w / 4, 2, 0xFFFFFF, 110);
    }
}

void stageTouch(lv_event_t* e)
{
    lv_indev_t* d = lv_indev_active();
    if (!d || lv_indev_get_type(d) != LV_INDEV_TYPE_POINTER) return;
    lv_point_t p;
    lv_indev_get_point(d, &p);
    lv_area_t o;
    lv_obj_get_coords(U.stage, &o);
    const int x = p.x - o.x1;
    static bool top = false;
    if (lv_event_get_code(e) == LV_EVENT_PRESSED) {
        top = p.y - o.y1 < kTopH;
        if (top) {
            if (x < W / 2 && U.ev.nextScale) U.ev.nextScale();
            if (x >= W / 2 && U.ev.nextSize) U.ev.nextSize();
        }
    }
    if (!top && U.ev.vowel) U.ev.vowel(clampf((float)(x - 32) / (float)(W - 64), 0, 1));
}

/// Where a mouth stands and what it looks like now.
Pose poseOf(int i, const Mouth& m, const UiState& s)
{
    const bool b = big(i);
    const float t = (float)U.frame * 0.033f;
    /* Up at once, down slowly; open as loud as they sing. */
    const float on = clampf(m.level * 2.2f, 0, 1);
    U.rise[i] += ((m.level > 0.03f ? 1.0f : 0.0f) - U.rise[i]) * (m.level > 0.03f ? 0.40f : 0.10f);
    U.open[i] += (on * (1.0f - 0.97f * clampf(m.shut, 0, 1)) - U.open[i]) * 0.6f;

    const float v = clampf(U.rise[i] > 0.05f ? m.vowel : s.vowel * 4.0f, 0, 4);
    const int k = std::min(kVowels - 2, (int)v);
    const float f = v - (float)k;
    const float sw = kShape[k].w + (kShape[k + 1].w - kShape[k].w) * f;
    const float sh = kShape[k].h + (kShape[k + 1].h - kShape[k].h) * f;
    const float op = U.open[i];
    const float breath = std::sin(t * 1.7f + (float)i * 0.9f);
    const float mw = b ? 50.0f * kGrown[s.size] : 20.0f, mh = b ? 42.0f * kGrown[s.size] : 24.0f;
    if (U.hits[i] != m.hits) {
        U.hits[i] = m.hits;
        U.hop[i] = b ? 5.0f : 7.0f;                    // every syllable jumps a little
    }
    U.hop[i] *= 0.72f;

    Pose p;
    p.w = (int16_t)std::lround(mw * (kClosed.w + (sw - kClosed.w) * op) * (0.92f + 0.12f * m.level));
    p.h = (int16_t)std::lround(mh * sh * op * (0.85f + 0.25f * m.level));
    /* Nobody sings: they breathe through parted lips. */
    if (b && U.rise[i] < 0.1f) p.h = std::max(p.h, (int16_t)std::lround(3.4f * breath - 0.4f));
    float rest, up;
    if (b) {
        p.x = (int16_t)(40 + 80 * i);
        rest = 200.0f - 2.0f * (float)i + 2.0f * breath;
        up = 207.0f - 1.45f * (m.midi - 38.0f);
    } else {
        p.x = (int16_t)(20 + (i - kParts) * 280 / 11);
        rest = 134.0f - 1.6f * (float)(i - kParts) + 1.4f * breath;
        const float low = (float)soloMidi(s.key, s.scale, s.size, kParts);
        up = 112.0f - 2.6f * clampf(m.midi - low, -3, 22);
    }
    p.y = (int16_t)std::lround(rest + (clampf(up, 64, 206) - rest) * U.rise[i] - U.hop[i]);
    const float light = 0.50f + 0.50f * U.rise[i];
    const uint32_t c = scaleColor(vowelColor(v), std::round(light * 12.0f) / 12.0f);
    p.lip = c & 0xFCFCFC;
    p.teeth = (uint8_t)((int)(clampf(v - 2.3f, 0, 1) * op * 7.0f) * 32);
    p.glow = (uint8_t)((int)(U.rise[i] * m.level * 5.0f) * 13);
    return p;
}

} // namespace

uint32_t scaleColor(uint32_t c, float k)
{
    k = clampf(k, 0, 1);
    return (uint32_t)((float)(c >> 16 & 255) * k) << 16 | (uint32_t)((float)(c >> 8 & 255) * k) << 8 | (uint32_t)((float)(c & 255) * k);
}

uint32_t vowelColor(float v)
{
    v = clampf(v, 0, 4);
    const int i = std::min(kVowels - 2, (int)v);
    const float f = v - (float)i;
    uint32_t out = 0;
    for (int s = 16; s >= 0; s -= 8) {
        const float a = (float)(kColor[i] >> s & 255), b = (float)(kColor[i + 1] >> s & 255);
        out |= (uint32_t)(a + (b - a) * f) << s;
    }
    return out;
}

lv_obj_t* uiCreate(lv_obj_t* parent, const UiEvents& ev)
{
    U = Ui{};
    U.ev = ev;
    U.root = lv_obj_create(parent);
    lv_obj_remove_style_all(U.root);
    lv_obj_set_size(U.root, W, H);
    lv_obj_set_style_bg_color(U.root, lv_color_hex(kBack), 0);
    lv_obj_set_style_bg_opa(U.root, LV_OPA_COVER, 0);
    lv_obj_remove_flag(U.root, LV_OBJ_FLAG_SCROLLABLE);

    U.stage = lv_obj_create(U.root);
    lv_obj_remove_style_all(U.stage);
    lv_obj_set_size(U.stage, W, H);
    lv_obj_add_flag(U.stage, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(U.stage, (lv_obj_flag_t)(LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_GESTURE_BUBBLE));
    lv_obj_add_flag(U.stage, crosspad_gui::kDragsHorizontal);   // the vowel's, not the back swipe
    lv_obj_add_event_cb(U.stage, stageDraw, LV_EVENT_DRAW_MAIN, nullptr);
    lv_obj_add_event_cb(U.stage, stageTouch, LV_EVENT_PRESSED, nullptr);
    lv_obj_add_event_cb(U.stage, stageTouch, LV_EVENT_PRESSING, nullptr);

    U.left = label(U.root, &lv_font_montserrat_16, kDim);
    lv_obj_align(U.left, LV_ALIGN_TOP_LEFT, 10, 12);
    U.right = label(U.root, &lv_font_montserrat_16, kDim);
    lv_obj_align(U.right, LV_ALIGN_TOP_RIGHT, -10, 12);
    U.mid = label(U.root, &lv_font_montserrat_24, kInk);
    lv_obj_align(U.mid, LV_ALIGN_TOP_MID, 0, 4);
    for (int i = 0; i < kVowels; ++i) {
        U.letter[i] = label(U.root, &lv_font_montserrat_24, kColor[i]);
        lv_label_set_text(U.letter[i], kVowelName[i]);
        lv_obj_align(U.letter[i], LV_ALIGN_TOP_MID, (i - 2) * 64, 2);
        show(U.letter[i], false);
    }
    U.bar = lv_obj_create(U.root);
    U.fill = lv_obj_create(U.root);
    for (lv_obj_t* o : {U.bar, U.fill}) {
        lv_obj_remove_style_all(o);
        lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(o, 2, 0);
        lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
        show(o, false);
    }
    lv_obj_set_size(U.bar, 256 + 8, 4);
    lv_obj_set_pos(U.bar, 28, 38);
    lv_obj_set_style_bg_color(U.bar, lv_color_hex(0x2A2433), 0);
    lv_obj_set_size(U.fill, 8, 8);
    lv_obj_set_style_radius(U.fill, 4, 0);
    lv_obj_set_pos(U.fill, 28, 36);

    U.hint = label(U.root, &lv_font_montserrat_14, kInk);
    lv_obj_set_width(U.hint, W);
    lv_obj_set_style_text_align(U.hint, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(U.hint, LV_ALIGN_TOP_MID, 0, kTopH);
    show(U.hint, false);
    return U.root;
}

void uiForget() { U = Ui{}; }

void uiShowParam()
{
    U.shownAt = lv_tick_get();
    U.showing = true;
}

void uiFrame(const UiState& s, const Mouth m[kGroups])
{
    if (!U.root) return;
    ++U.frame;
    if (U.showing && lv_tick_get() - U.shownAt > kShowMs) U.showing = false;

    // ── the top line ──
    const bool vowels = s.opening || (U.showing && s.param == Param::Vowel);
    const bool edit = U.showing && !vowels;
    char l[24] = "", c[24] = "", r[24] = "";
    float at = -1;
    if (vowels) {
        at = s.vowel + 0.6f * (1.0f - s.vowel) * s.open;
    } else if (edit) {
        switch (s.param) {
        case Param::Size:
            std::snprintf(l, sizeof l, "SIZE");
            std::snprintf(r, sizeof r, "%s", kSizeDefs[s.size].name);
            at = (float)s.size / (kSizes - 1);
            break;
        case Param::Hall:
            std::snprintf(l, sizeof l, "HALL");
            std::snprintf(r, sizeof r, "%d", (int)std::lround(s.hall * 100));
            at = s.hall;
            break;
        default:
            std::snprintf(l, sizeof l, "KEY");
            std::snprintf(r, sizeof r, "%s %s", kKeyName[s.key], kScaleDefs[s.scale].name);
            break;
        }
    } else {
        std::snprintf(l, sizeof l, "%s %s", kKeyName[s.key], kScaleDefs[s.scale].name);
        std::snprintf(r, sizeof r, "%s", kSizeDefs[s.size].name);
        if (s.chordPad >= 0) chordName(s.key, s.scale, s.chordPad, s.bassPad, c, sizeof c);
        if (std::strlen(c) > 5) l[0] = r[0] = 0;       // Bdim/E needs the line for itself
    }
    static bool wasEdit = false;
    if (wasEdit != edit) {
        wasEdit = edit;
        for (lv_obj_t* o : {U.left, U.right}) {
            lv_obj_set_style_text_font(o, edit ? &lv_font_montserrat_24 : &lv_font_montserrat_16, 0);
            lv_obj_set_style_text_color(o, lv_color_hex(edit && o == U.right ? kInk : kDim), 0);
        }
        lv_obj_align(U.left, LV_ALIGN_TOP_LEFT, 10, edit ? 6 : 12);
        lv_obj_align(U.right, LV_ALIGN_TOP_RIGHT, -10, edit ? 6 : 12);
    }
    text(U.left, l);
    text(U.right, r);
    text(U.mid, c);
    for (int i = 0; i < kVowels; ++i) {
        show(U.letter[i], vowels);
        if (!vowels) continue;
        const float near = 1.0f - std::min(1.0f, std::fabs(at * 4.0f - (float)i));
        const lv_opa_t o = (lv_opa_t)(((int)(80 + 175 * near)) & ~7);
        if (lv_obj_get_style_text_opa(U.letter[i], LV_PART_MAIN) != o) lv_obj_set_style_text_opa(U.letter[i], o, 0);
    }
    show(U.bar, at >= 0);
    show(U.fill, at >= 0);
    if (at >= 0) {
        const int x = 28 + (int)std::lround(at * 256.0f);
        if (lv_obj_get_style_x(U.fill, LV_PART_MAIN) != x) lv_obj_set_x(U.fill, x);
        const lv_color_t col = lv_color_hex(vowels ? vowelColor(at * 4.0f) : kInk);
        if (!lv_color_eq(lv_obj_get_style_bg_color(U.fill, LV_PART_MAIN), col)) lv_obj_set_style_bg_color(U.fill, col, 0);
    }

    const char* hint = edit && s.param == Param::Key ? "HOLD THE KNOB: NEXT SCALE" : s.hint;
    if (hint) text(U.hint, hint);
    show(U.hint, hint != nullptr);

    // ── the mouths ──
    lv_area_t o;
    lv_obj_get_coords(U.stage, &o);
    for (int i = 0; i < kGroups; ++i) {
        const Pose p = poseOf(i, m[i], s);
        Pose& was = U.pose[i];
        if (p == was) continue;
        const lv_area_t a = headArea(i, was), b = headArea(i, p);
        lv_area_t d = {std::min(a.x1, b.x1), std::min(a.y1, b.y1), std::max(a.x2, b.x2), std::max(a.y2, b.y2)};
        if (p.lip != was.lip) d.y2 = H - 1;            // the stem has its colour
        d.x1 += o.x1;
        d.x2 += o.x1;
        d.y1 += o.y1;
        d.y2 += o.y1;
        was = p;
        lv_obj_invalidate_area(U.stage, &d);
    }
}

} // namespace choir
