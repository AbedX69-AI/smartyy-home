#pragma once
/*
 * Host-test stub of LVGL.
 *
 * Only the surface `notify.cpp` touches — enough to compile and run the real
 * shipping component instead of a testable copy of it. The point is not to
 * simulate a display: it is to let the queue, timing and history logic be
 * exercised as it actually ships, and to make object lifetime observable.
 *
 * Every lv_obj_create()/lv_label_create() is counted and every lv_obj_delete()
 * is matched against it, so a leaked banner — one created without the previous
 * one being deleted — is something a test can assert on. On a device that leak
 * is a slow heap drain nobody notices until a panel that has been up for a
 * week stops redrawing.
 */
#include <cstdint>

/* ─── Types ──────────────────────────────────────────────────────────────── */

typedef struct {
    uint32_t hex;
} lv_color_t;

struct lv_obj_t {
    bool alive;
    lv_obj_t* parent;
    int32_t x, y;
    int32_t w, h;
    lv_color_t bg;
    char text[128];
};

typedef struct {
    void* var;
    int32_t start, end;
    uint32_t duration;
    void (*exec)(void*, int32_t);
} lv_anim_t;

/* ─── Constants ──────────────────────────────────────────────────────────── */

#define LV_OPA_90         230
#define LV_ALIGN_LEFT_MID 1
#define LV_LABEL_LONG_DOT 2

#define LV_SYMBOL_BELL    "\xEF\x83\xB3"
#define LV_SYMBOL_OK      "\xEF\x80\x8C"
#define LV_SYMBOL_WARNING "\xEF\x81\xB1"
#define LV_SYMBOL_CLOSE   "\xEF\x80\x8D"

/* ─── Test-side observation ──────────────────────────────────────────────── */

/** Objects created minus objects deleted. Nonzero after a dismiss is a leak. */
int lv_test_live_objects(void);

/** Reset the bookkeeping between tests. */
void lv_test_reset(void);

/** The most recently created object, whatever it was. */
lv_obj_t* lv_test_last_created(void);

/** How many animations were started. */
int lv_test_anim_count(void);

/* ─── The stubbed API ────────────────────────────────────────────────────── */

lv_color_t lv_color_hex(uint32_t c);
lv_obj_t* lv_screen_active(void);
lv_obj_t* lv_obj_create(lv_obj_t* parent);
lv_obj_t* lv_label_create(lv_obj_t* parent);
void lv_obj_delete(lv_obj_t* obj);
void lv_obj_set_size(lv_obj_t* obj, int32_t w, int32_t h);
void lv_obj_set_pos(lv_obj_t* obj, int32_t x, int32_t y);
void lv_obj_set_y(lv_obj_t* obj, int32_t y);
void lv_obj_set_width(lv_obj_t* obj, int32_t w);
void lv_obj_align(lv_obj_t* obj, int align, int32_t x, int32_t y);
void lv_obj_set_style_bg_color(lv_obj_t* obj, lv_color_t c, int part);
void lv_obj_set_style_bg_opa(lv_obj_t* obj, int opa, int part);
void lv_obj_set_style_radius(lv_obj_t* obj, int32_t r, int part);
void lv_obj_set_style_border_width(lv_obj_t* obj, int32_t w, int part);
void lv_obj_set_style_pad_all(lv_obj_t* obj, int32_t p, int part);
void lv_obj_set_style_text_color(lv_obj_t* obj, lv_color_t c, int part);
void lv_label_set_text(lv_obj_t* obj, const char* text);
void lv_label_set_long_mode(lv_obj_t* obj, int mode);

void lv_anim_init(lv_anim_t* a);
void lv_anim_set_var(lv_anim_t* a, void* var);
void lv_anim_set_values(lv_anim_t* a, int32_t start, int32_t end);
void lv_anim_set_duration(lv_anim_t* a, uint32_t ms);
void lv_anim_set_exec_cb(lv_anim_t* a, void (*cb)(void*, int32_t));
void lv_anim_start(lv_anim_t* a);
