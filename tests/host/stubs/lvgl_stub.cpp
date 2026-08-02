/*
 * Host-test stub of LVGL — see stubs/lvgl.h for why this exists.
 *
 * Objects come from a fixed pool rather than the heap so that a use-after-free
 * shows up as a test failure (`alive == false`) instead of as whatever the
 * allocator happens to leave behind, which is the difference between a test
 * that fails and a test that passes for the wrong reason.
 */
#include "lvgl.h"

#include <cstring>

namespace {

constexpr int POOL = 256;

lv_obj_t g_pool[POOL];
int g_used  = 0; /* high-water mark into the pool */
int g_live  = 0; /* created minus deleted */
int g_anims = 0;
lv_obj_t g_screen;
lv_obj_t* g_last = nullptr;

lv_obj_t* alloc(lv_obj_t* parent) {
    if (g_used >= POOL) {
        return nullptr; /* a test leaked hard; the assertions will say so */
    }
    lv_obj_t* o = &g_pool[g_used++];
    std::memset(o, 0, sizeof(*o));
    o->alive  = true;
    o->parent = parent;
    g_live++;
    g_last = o;
    return o;
}

}  // namespace

int lv_test_live_objects(void) {
    return g_live;
}

void lv_test_reset(void) {
    std::memset(g_pool, 0, sizeof(g_pool));
    g_used  = 0;
    g_live  = 0;
    g_anims = 0;
    g_last  = nullptr;
    std::memset(&g_screen, 0, sizeof(g_screen));
    g_screen.alive = true;
}

lv_obj_t* lv_test_last_created(void) {
    return g_last;
}

int lv_test_anim_count(void) {
    return g_anims;
}

lv_color_t lv_color_hex(uint32_t c) {
    lv_color_t out;
    out.hex = c;
    return out;
}

lv_obj_t* lv_screen_active(void) {
    g_screen.alive = true;
    return &g_screen;
}

lv_obj_t* lv_obj_create(lv_obj_t* parent) {
    return alloc(parent);
}

lv_obj_t* lv_label_create(lv_obj_t* parent) {
    return alloc(parent);
}

void lv_obj_delete(lv_obj_t* obj) {
    if (obj == nullptr || !obj->alive) {
        return;
    }
    obj->alive = false;
    g_live--;

    /*
     * Deleting a container deletes its children — real LVGL behaviour, and the
     * reason notify's two labels do not have to be tracked separately.
     */
    for (int i = 0; i < g_used; i++) {
        if (g_pool[i].alive && g_pool[i].parent == obj) {
            g_pool[i].alive = false;
            g_live--;
        }
    }
}

void lv_obj_set_size(lv_obj_t* obj, int32_t w, int32_t h) {
    if (obj) {
        obj->w = w;
        obj->h = h;
    }
}

void lv_obj_set_pos(lv_obj_t* obj, int32_t x, int32_t y) {
    if (obj) {
        obj->x = x;
        obj->y = y;
    }
}

void lv_obj_set_y(lv_obj_t* obj, int32_t y) {
    if (obj) {
        obj->y = y;
    }
}

void lv_obj_set_width(lv_obj_t* obj, int32_t w) {
    if (obj) {
        obj->w = w;
    }
}

void lv_obj_align(lv_obj_t*, int, int32_t, int32_t) {}

void lv_obj_set_style_bg_color(lv_obj_t* obj, lv_color_t c, int) {
    if (obj) {
        obj->bg = c;
    }
}

void lv_obj_set_style_bg_opa(lv_obj_t*, int, int) {}
void lv_obj_set_style_radius(lv_obj_t*, int32_t, int) {}
void lv_obj_set_style_border_width(lv_obj_t*, int32_t, int) {}
void lv_obj_set_style_pad_all(lv_obj_t*, int32_t, int) {}
void lv_obj_set_style_text_color(lv_obj_t*, lv_color_t, int) {}

void lv_label_set_text(lv_obj_t* obj, const char* text) {
    if (obj == nullptr || text == nullptr) {
        return;
    }
    std::strncpy(obj->text, text, sizeof(obj->text) - 1);
    obj->text[sizeof(obj->text) - 1] = '\0';
}

void lv_label_set_long_mode(lv_obj_t*, int) {}

void lv_anim_init(lv_anim_t* a) {
    if (a) {
        std::memset(a, 0, sizeof(*a));
    }
}

void lv_anim_set_var(lv_anim_t* a, void* var) {
    if (a) {
        a->var = var;
    }
}

void lv_anim_set_values(lv_anim_t* a, int32_t start, int32_t end) {
    if (a) {
        a->start = start;
        a->end   = end;
    }
}

void lv_anim_set_duration(lv_anim_t* a, uint32_t ms) {
    if (a) {
        a->duration = ms;
    }
}

void lv_anim_set_exec_cb(lv_anim_t* a, void (*cb)(void*, int32_t)) {
    if (a) {
        a->exec = cb;
    }
}

void lv_anim_start(lv_anim_t* a) {
    g_anims++;
    /*
     * Run the animation straight to its end value. Real LVGL would tween over
     * the duration from its own tick handler; jumping to the final frame is
     * enough to prove the callback is wired to something that moves the banner
     * on screen, which is the part that has been wrong before.
     */
    if (a && a->exec && a->var) {
        a->exec(a->var, a->end);
    }
}
