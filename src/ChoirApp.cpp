// SPDX-License-Identifier: GPL-3.0-or-later
//
// Choir: a small choir that sings under the fingers. The one app of the choir
// firmware kit: the render is the choir's engine on the FX bus. The pads go
// straight into the engine's atomics from their own task; the screen and the
// pads' colours follow from one timer.

#include <atomic>
#include <chrono>
#include <memory>
#include <thread>

#include <crosspad/app/AppRegistrar.hpp>
#include <crosspad/audio/IFxBus.hpp>
#include <crosspad/led/RgbColor.hpp>
#include <crosspad/pad/IPadLogicHandler.hpp>
#include <crosspad/pad/PadManager.hpp>
#include <crosspad/platform/PlatformServices.hpp>
#include <crosspad/settings/IKeyValueStore.hpp>

#include "crosspad-gui/components/app_icon.h"
#include "crosspad-gui/components/encoder_accel.h"
#include "crosspad-gui/components/power_gesture.h"
#include "crosspad-gui/components/ui_modal.h"
#include "crosspad-gui/fw/IFwViewService.h"
#include "crosspad-gui/platform/IGuiPlatform.h"
#include "crosspad-gui/widgets/gui_helpers.h"

#include "lvgl.h"

#include "ChoirEngine.hpp"
#include "ChoirHarmony.hpp"
#include "ChoirUi.hpp"
#include "PadTouch.hpp"

using namespace choir;

namespace {

constexpr const char* kPadLogicName = "Choir";
constexpr uint32_t kFrameMs = 33;
constexpr float kTurn = 1.0f / 12.0f;  // a detent of the knob over a held pad
/* Pads that feel pressure open the mouths; without them (the simulator) the
 * knob does while a pad is held. */
#ifdef ESP_PLATFORM
constexpr bool kKnobOpens = false;
#else
constexpr bool kKnobOpens = true;
#endif
constexpr int kLearnedHits = 10;       // the hint goes after so many notes, tried or not

ChoirEngine s_engine;                  // lives as long as the firmware: the render may hold it a block after detach

crosspad::IFxBus* bus() { return crosspad::getPlatformServices().fxBus; }

/* ── The pads (their own task, or several) ───────────────────────────── */

std::atomic<uint16_t> s_held{0};
std::atomic<uint8_t> s_finger[16];     // the pads' own pressure
std::atomic<uint8_t> s_knob{0};        // the knob's, for every held pad
std::atomic<uint32_t> s_hits{0};
std::atomic<int> s_pressure[16], s_pan[16];     // as the pad sent them

void press(uint8_t pad)
{
    const uint8_t a = s_finger[pad].load(std::memory_order_relaxed), b = s_knob.load(std::memory_order_relaxed);
    s_engine.setPressure(pad, a > b ? a : b);
}

class ChoirPadLogic : public crosspad::IPadLogicHandler {
public:
    void onActivate(crosspad::PadManager&) override {}
    void onDeactivate(crosspad::PadManager& pm) override
    {
        for (uint8_t i = 0; i < 16; ++i) {
            s_engine.padUp(i);
            pm.setPadColor(i, crosspad::RgbColor(0, 0, 0));
        }
        s_held.store(0, std::memory_order_relaxed);
    }
    void onPadPress(crosspad::PadManager&, uint8_t pad, uint8_t velocity) override
    {
        if (pad > 15) return;
#ifndef ESP_PLATFORM
        /* A mouse and a keyboard always strike at 127. Played slowly that is
         * meant as a sung note, played fast as syllables. */
        static std::atomic<uint32_t> last[2] = {};     // the chord row, the rest
        const uint32_t now = lv_tick_get();
        const uint32_t since = now - last[pad >= kParts].exchange(now, std::memory_order_relaxed);
        if (velocity == 127 && since > 330) velocity = 92;
#endif
        s_finger[pad].store(0, std::memory_order_relaxed);
        s_pressure[pad].store(0, std::memory_order_relaxed);
        s_pan[pad].store(0, std::memory_order_relaxed);
        s_engine.setPan(pad, 0);
        press(pad);
        s_held.fetch_or((uint16_t)(1u << pad), std::memory_order_relaxed);
        s_hits.fetch_add(1, std::memory_order_relaxed);
        s_engine.padDown(pad, velocity);
    }
    void onPadRelease(crosspad::PadManager&, uint8_t pad) override
    {
        if (pad > 15) return;
        s_held.fetch_and((uint16_t)~(1u << pad), std::memory_order_relaxed);
        s_engine.padUp(pad);
    }
    void onPadPressure(crosspad::PadManager&, uint8_t pad, uint8_t pressure) override
    {
        if (pad > 15 || !(s_held.load(std::memory_order_relaxed) & (1u << pad))) return;
        s_pressure[pad].store(pressure, std::memory_order_relaxed);
        touch(pad);
    }
    void onPadPan(crosspad::PadManager&, uint8_t pad, int8_t pan) override
    {
        if (pad > 15 || !(s_held.load(std::memory_order_relaxed) & (1u << pad))) return;
        s_pan[pad].store(pan, std::memory_order_relaxed);
        touch(pad);
    }

private:
    /* Harder: the mouths open. A side of the pad: a darker or a brighter
     * vowel, this pad's voices only. */
    static void touch(uint8_t pad)
    {
        const PadTouch t = PadTouch::from(s_pressure[pad].load(std::memory_order_relaxed), s_pan[pad].load(std::memory_order_relaxed));
        s_finger[pad].store((uint8_t)(255 * t.force), std::memory_order_relaxed);
        s_engine.setPan(pad, t.lean);
        press(pad);
    }
};
std::shared_ptr<ChoirPadLogic> s_padLogic;

/* ── LVGL thread ─────────────────────────────────────────────────────── */

UiState s_ui;
lv_timer_t* s_timer = nullptr;
lv_group_t* s_group = nullptr;
lv_group_t* s_prevGroup = nullptr;
uint32_t s_backToken = 0;
uint32_t s_padColor[16];
bool s_pushed = false, s_pushUsed = false, s_opened = false;
int s_openWay = 0;                     // the way the knob opens the mouths: whichever it was turned first
uint32_t s_lastHeld = 0;

lv_indev_t* navEncoder() { return crosspad_gui::getGuiPlatform().getNavigationEncoder(); }

void apply()
{
    s_engine.setVowel(s_ui.vowel);
    s_engine.setSize(s_ui.size);
    s_engine.setHall(s_ui.hall);
    s_engine.setKey(s_ui.key, s_ui.scale);
}

/* What the knob and the screen have set, kept: written once it has stood still a while. */
constexpr const char* kNs = "choir";
constexpr uint32_t kSaveAfterMs = 2000;
struct Kept {
    int vowel = 0, hall = 0;       // hundredths
    int size = 0, key = 0, scale = 0;
    bool operator==(const Kept& o) const
    {
        return vowel == o.vowel && hall == o.hall && size == o.size && key == o.key && scale == o.scale;
    }
};
Kept s_kept, s_seen;
uint32_t s_seenAt = 0;

Kept settings()
{
    return {(int)(s_ui.vowel * 100.0f + 0.5f), (int)(s_ui.hall * 100.0f + 0.5f), s_ui.size, s_ui.key, s_ui.scale};
}

void restore()
{
    crosspad::IKeyValueStore* kv = crosspad::getPlatformServices().kvStore;
    if (kv && kv->readBool(kNs, "saved", false)) {
        s_ui.vowel = (float)LV_CLAMP(0, (int)kv->readI32(kNs, "vowel", 42), 100) / 100.0f;
        s_ui.hall = (float)LV_CLAMP(0, (int)kv->readI32(kNs, "hall", 45), 100) / 100.0f;
        s_ui.size = LV_CLAMP(0, (int)kv->readI32(kNs, "size", 3), kSizes - 1);
        s_ui.key = LV_CLAMP(0, (int)kv->readI32(kNs, "key", 0), 11);
        s_ui.scale = LV_CLAMP(0, (int)kv->readI32(kNs, "scale", 0), kScales - 1);
    }
    s_kept = s_seen = settings();
}

void keep(bool now)
{
    const Kept k = settings();
    if (!(k == s_seen)) {
        s_seen = k;
        s_seenAt = lv_tick_get();
    }
    if (k == s_kept || (!now && lv_tick_elaps(s_seenAt) < kSaveAfterMs)) return;
    s_kept = k;
    crosspad::IKeyValueStore* kv = crosspad::getPlatformServices().kvStore;
    if (!kv) return;
    kv->saveI32(kNs, "vowel", k.vowel);
    kv->saveI32(kNs, "hall", k.hall);
    kv->saveI32(kNs, "size", k.size);
    kv->saveI32(kNs, "key", k.key);
    kv->saveI32(kNs, "scale", k.scale);
    kv->saveBool(kNs, "saved", true);
}

void setKnob(float open)
{
    s_ui.open = open < 0 ? 0 : open > 1 ? 1 : open;
    s_knob.store((uint8_t)(s_ui.open * 255.0f + 0.5f), std::memory_order_relaxed);
    const uint16_t held = s_held.load(std::memory_order_relaxed);
    for (uint8_t i = 0; i < 16; ++i) {
        if (held & (1u << i)) press(i);
    }
}

float step01(float v, float d)
{
    v += d;
    return v < 0.001f ? 0.0f : v > 0.999f ? 1.0f : v;
}

void turn(int d)
{
    if (kKnobOpens && s_held.load(std::memory_order_relaxed)) {
        s_opened = true;
        s_ui.opening = true;
        if (!s_openWay) s_openWay = d > 0 ? 1 : -1;
        setKnob(s_ui.open + (float)(d * s_openWay) * kTurn);
        return;
    } else {
        switch (s_ui.param) {
        case Param::Vowel: s_ui.vowel = step01(s_ui.vowel, (float)d / 16.0f); break;
        case Param::Size: s_ui.size = LV_CLAMP(0, s_ui.size + d, kSizes - 1); break;
        case Param::Hall: s_ui.hall = step01(s_ui.hall, (float)d * 0.05f); break;
        default: s_ui.key = (s_ui.key + d + 12) % 12; break;
        }
    }
    apply();
    uiShowParam();
}

void onVowel(float v)
{
    s_ui.param = Param::Vowel;
    s_ui.vowel = v;
    apply();
    uiShowParam();
}
void onNextScale()
{
    s_ui.param = Param::Key;
    s_ui.scale = (s_ui.scale + 1) % kScales;
    apply();
    uiShowParam();
}
void onNextSize()
{
    s_ui.param = Param::Size;
    s_ui.size = (s_ui.size + 1) % kSizes;
    apply();
    uiShowParam();
}

void onEncoder(lv_event_t* e)
{
    const lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_PRESSED) {
        s_pushed = true;
        s_pushUsed = false;
        return;
    }
    if (c == LV_EVENT_LONG_PRESSED) {  // held: the next scale
        s_pushUsed = true;
        onNextScale();
        return;
    }
    if (c == LV_EVENT_RELEASED || c == LV_EVENT_PRESS_LOST) {
        if (s_pushed && !s_pushUsed && c == LV_EVENT_RELEASED) {
            s_ui.param = (Param)(((int)s_ui.param + 1) % (int)Param::Count);
            uiShowParam();
        }
        s_pushed = false;
        if (s_group) lv_group_set_editing(s_group, true);
        return;
    }
    if (c != LV_EVENT_KEY) return;
    const uint32_t k = lv_event_get_key(e);
    if (k != LV_KEY_LEFT && k != LV_KEY_RIGHT && k != LV_KEY_ENTER) return;
    lv_event_stop_processing(e);
    if (k != LV_KEY_ENTER) turn(k == LV_KEY_RIGHT ? 1 : -1);
}

/* In a kit with a home screen the click closes the app; alone in its own there
 * is only the launcher to go back to. */
bool onPowerBack(void*)
{
#ifdef CHOIR_ONLY_APP
    ui_modal_confirm("Leave Choir", "Leave Choir and restart the CrossPad?", "Leave", "Cancel",
                     [](bool yes, void*) {
                         if (!yes) return;
                         keep(true);
                         crosspad_gui::fwViewService().flowSwitchAndRestart(true);
                     },
                     nullptr, nullptr);
    return true;
#else
    return false;
#endif
}

/* Every pad says what it will sing: the bottom row the chords, warm white; the
 * rest in the vowel's colour, the tonic and the notes of the held chord
 * brighter; one that sings, in the colour its mouth has. */
uint32_t padColor(int i, const Mouth m[kGroups])
{
    if (i < kParts) {
        const bool up = s_ui.chordPad == i, low = s_ui.bassPad == i;
        if (up) return scaleColor(vowelColor(m[3].vowel), 0.55f + 0.45f * m[3].level);
        if (low) return scaleColor(vowelColor(m[0].vowel), 0.40f + 0.30f * m[0].level);
        return 0x382A18;
    }
    if (m[i].level > 0.05f && (s_held.load(std::memory_order_relaxed) & (1u << i)))
        return scaleColor(vowelColor(m[i].vowel), 0.55f + 0.45f * m[i].level);
    const int midi = soloMidi(s_ui.key, s_ui.scale, s_ui.size, i);
    float k = (i - kParts) % 7 == 0 ? 0.32f : 0.12f;
    if (s_ui.chordPad >= 0) k = isChordTone(s_ui.key, s_ui.scale, s_ui.chordPad, midi) ? 0.36f : 0.07f;
    if (m[i].level > 0.05f) k += 0.4f * m[i].level;
    return scaleColor(vowelColor(s_ui.vowel * 4.0f), k);
}

void frame(lv_timer_t*)
{
    keep(false);
    const uint32_t now = lv_tick_get();
    if (s_held.load(std::memory_order_relaxed)) s_lastHeld = now;
    else if (now - s_lastHeld > 400 && (s_ui.opening || s_ui.open > 0)) {
        s_openWay = 0;
        s_ui.opening = false;          // everyone let go: the next note starts on the vowel again
        setKnob(0);
    }
    Mouth m[kGroups];
    for (int i = 0; i < kGroups; ++i) s_engine.mouth(i, m[i]);
    s_ui.chordPad = s_engine.chordPad();
    s_ui.bassPad = s_engine.bassPad();
    s_ui.hint = s_opened || s_hits.load(std::memory_order_relaxed) > kLearnedHits ? nullptr : kKnobOpens ? "HOLD A PAD + TURN THE KNOB" : "HOLD A PAD, PRESS HARDER";
    uiFrame(s_ui, m);

    crosspad::PadManager& pm = crosspad::getPadManager();
    for (uint8_t i = 0; i < 16; ++i) {
        const uint32_t c = padColor(i, m);
        if (c == s_padColor[i]) continue;
        s_padColor[i] = c;
        pm.setPadColor(i, crosspad::RgbColor((uint8_t)(c >> 16), (uint8_t)(c >> 8), (uint8_t)c));
    }
}

lv_obj_t* lv_CreateChoir(lv_obj_t* parent, App*)
{
    restore();
    apply();
    if (crosspad::IFxBus* b = bus()) {
        for (int s = 0; s < (int)crosspad::FxSource::Count; ++s) b->setSend((crosspad::FxSource)s, 0.0f);
        for (int o = 0; o < (int)crosspad::FxOutput::Count; ++o) b->setReturn((crosspad::FxOutput)o, true);
        b->attach(&s_engine);
    }
    lv_obj_t* root = uiCreate(parent, {onVowel, onNextScale, onNextSize});

    lv_obj_t* input = lv_obj_create(root);
    lv_obj_remove_style_all(input);
    lv_obj_set_size(input, 1, 1);
    lv_obj_set_pos(input, -8, -8);     // its focus is a dot on the screen else
    lv_obj_remove_flag(input, LV_OBJ_FLAG_SCROLLABLE);   // LVGL keeps a long press from a scrollable one
    lv_obj_add_flag(input, crosspad_gui::kOwnEncoderSteps);
    s_group = lv_group_create();
    lv_group_add_obj(s_group, input);
    lv_obj_add_event_cb(input, onEncoder, static_cast<lv_event_code_t>(LV_EVENT_KEY | LV_EVENT_PREPROCESS), nullptr);
    lv_obj_add_event_cb(input, onEncoder, LV_EVENT_PRESSED, nullptr);
    lv_obj_add_event_cb(input, onEncoder, LV_EVENT_LONG_PRESSED, nullptr);
    lv_obj_add_event_cb(input, onEncoder, LV_EVENT_RELEASED, nullptr);
    lv_obj_add_event_cb(input, onEncoder, LV_EVENT_PRESS_LOST, nullptr);
    if (lv_indev_t* nav = navEncoder()) {
        s_prevGroup = lv_indev_get_group(nav);
        lv_indev_set_group(nav, s_group);
    }
    lv_group_focus_obj(input);
    lv_group_set_editing(s_group, true);
    s_backToken = crosspad_gui::ui_back_push(onPowerBack, nullptr);

    if (!s_padLogic) {
        s_padLogic = std::make_shared<ChoirPadLogic>();
        crosspad::getPadManager().registerPadLogic(kPadLogicName, s_padLogic);
    }
    for (auto& c : s_padColor) c = 0xFFFFFFFFu;
    s_timer = lv_timer_create(frame, kFrameMs, nullptr);
    return root;
}

void lv_DestroyChoir(lv_obj_t* root)
{
    if (s_timer) {
        lv_timer_delete(s_timer);
        s_timer = nullptr;
    }
    keep(true);
    if (crosspad::IFxBus* b = bus()) b->detach();
    /* The render may still be inside its last block; a few later it is not, and
     * the memory goes before the next app asks for its own. */
    std::this_thread::sleep_for(std::chrono::milliseconds(8));
    s_engine.unload();
    crosspad_gui::ui_back_remove(s_backToken);
    s_backToken = 0;
    if (lv_indev_t* nav = navEncoder()) lv_indev_restore_group(nav, s_prevGroup);
    if (s_group) {
        lv_group_delete_deferred(s_group);
        s_group = nullptr;
    }
    s_pushed = false;
    uiForget();
    if (root) lv_obj_delete_async(root);
}

} // namespace

REGISTER_APP_PL(Choir, nullptr, crosspad_gui::resolveAppIcon("choir.png"), lv_CreateChoir, lv_DestroyChoir, nullptr,
                nullptr, nullptr, 0, kPadLogicName)
