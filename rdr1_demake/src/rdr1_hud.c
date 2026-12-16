#include "rdr1_hud.h"
#include <string.h>

#define COL_BG_DARK     0xC814100E
#define COL_FRAME_SEPIA 0xE07A5C3E
#define COL_HEALTH_RED  0xFF2828B8
#define COL_STAMINA_TAN 0xFF56A8D4
#define COL_DEADEYE_GLD 0xFF38B8F0
#define COL_DEADEYE_ACT 0xFF2838E8
#define COL_TEXT_CREAM  0xFFF0E4CE
#define COL_TEXT_MUTED  0xFFA89880
#define COL_SEL_BOX     0xE8346CA8

typedef struct {
    float x, y;
    unsigned int color;
} HudVert2D;

static const unsigned char FONT5X7[128][7] = {
    [' '] = {0x00,0x00,0x00,0x00,0x00,0x00,0x00},
    ['-'] = {0x00,0x00,0x00,0x1F,0x00,0x00,0x00},
    ['/'] = {0x01,0x02,0x04,0x08,0x10,0x00,0x00},
    [':'] = {0x00,0x0C,0x0C,0x00,0x0C,0x0C,0x00},
    ['['] = {0x1E,0x10,0x10,0x10,0x10,0x10,0x1E},
    [']'] = {0x0F,0x02,0x02,0x02,0x02,0x02,0x0F},
    ['0'] = {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E},
    ['1'] = {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E},
    ['2'] = {0x0E,0x11,0x01,0x06,0x08,0x10,0x1F},
    ['3'] = {0x1F,0x02,0x04,0x02,0x01,0x11,0x0E},
    ['4'] = {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02},
    ['5'] = {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E},
    ['6'] = {0x06,0x08,0x10,0x1E,0x11,0x11,0x0E},
    ['7'] = {0x1F,0x01,0x02,0x04,0x08,0x08,0x08},
    ['8'] = {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E},
    ['9'] = {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C},
    ['A'] = {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11},
    ['B'] = {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E},
    ['C'] = {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E},
    ['D'] = {0x1C,0x12,0x11,0x11,0x11,0x12,0x1C},
    ['E'] = {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F},
    ['F'] = {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10},
    ['G'] = {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F},
    ['H'] = {0x11,0x11,0x11,0x1F,0x11,0x11,0x11},
    ['I'] = {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E},
    ['J'] = {0x07,0x02,0x02,0x02,0x12,0x12,0x0C},
    ['K'] = {0x11,0x12,0x14,0x18,0x14,0x12,0x11},
    ['L'] = {0x10,0x10,0x10,0x10,0x10,0x10,0x1F},
    ['M'] = {0x11,0x1B,0x15,0x15,0x11,0x11,0x11},
    ['N'] = {0x11,0x19,0x15,0x13,0x11,0x11,0x11},
    ['O'] = {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E},
    ['P'] = {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10},
    ['Q'] = {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D},
    ['R'] = {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11},
    ['S'] = {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E},
    ['T'] = {0x1F,0x04,0x04,0x04,0x04,0x04,0x04},
    ['U'] = {0x11,0x11,0x11,0x11,0x11,0x11,0x0E},
    ['V'] = {0x11,0x11,0x11,0x11,0x11,0x0A,0x04},
    ['W'] = {0x11,0x11,0x11,0x15,0x15,0x1B,0x11},
    ['X'] = {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11},
    ['Y'] = {0x11,0x11,0x0A,0x04,0x04,0x04,0x04},
    ['Z'] = {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F},
};

static float clamp01(float v) {
    if (v < 0.0f) return 0.0f;
    if (v > 1.0f) return 1.0f;
    return v;
}

static void draw_rect(float x, float y, float w, float h, unsigned int color) {
    HudVert2D *v = (HudVert2D *)sceGuGetMemory(2 * sizeof(HudVert2D));
    if (!v) return;
    v[0].x = x;     v[0].y = y;     v[0].color = color;
    v[1].x = x + w; v[1].y = y + h; v[1].color = color;
    sceGuDrawArray(GU_SPRITES, GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_2D, 2, NULL, v);
}

static void draw_text(float x, float y, float scale, unsigned int color, const char *str) {
    float cx = x;
    for (int i = 0; str[i] != '\0'; i++) {
        unsigned char ch = (unsigned char)str[i];
        if (ch >= 'a' && ch <= 'z') ch = (unsigned char)(ch - 'a' + 'A');
        const unsigned char *glyph = (ch < 128) ? FONT5X7[ch] : FONT5X7[' '];
        for (int row = 0; row < 7; row++) {
            unsigned char bits = glyph[row];
            for (int col = 0; col < 5; col++) {
                if (bits & (1 << (4 - col))) {
                    draw_rect(cx + col * scale, y + row * scale, scale, scale, color);
                }
            }
        }
        cx += 6.0f * scale;
    }
}

static void draw_stat_bar(float x, float y, float w, float h, float ratio, unsigned int fill_col) {
    ratio = clamp01(ratio);
    draw_rect(x - 1.0f, y - 1.0f, w + 2.0f, h + 2.0f, COL_FRAME_SEPIA);
    draw_rect(x, y, w, h, COL_BG_DARK);
    if (ratio > 0.001f) {
        draw_rect(x, y, w * ratio, h, fill_col);
    }
}

static void fmt_ammo(char *buf, size_t cap, int clip, int reserve) {
    int n = 0;
    int vals[2] = { clip, reserve };
    for (int k = 0; k < 2; k++) {
        int val = vals[k];
        if (val < 0) val = 0;
        char tmp[12];
        int t = 0;
        if (val == 0) tmp[t++] = '0';
        while (val > 0 && t < 10) {
            tmp[t++] = (char)('0' + (val % 10));
            val /= 10;
        }
        for (int j = t - 1; j >= 0 && (size_t)n + 1 < cap; j--) {
            buf[n++] = tmp[j];
        }
        if (k == 0 && (size_t)n + 1 < cap) buf[n++] = '/';
    }
    buf[n] = '\0';
}

void rdr1_hud_init(RdrHudState *hud) {
    memset(hud, 0, sizeof(*hud));
    hud->current_weapon = WEAPON_COLT45;
    hud->wheel_selected = WEAPON_COLT45;
    hud->health = 1.0f;
    hud->stamina = 1.0f;
    hud->dead_eye = 1.0f;
    hud->horse_stamina = 1.0f;

    hud->ammo_clip[WEAPON_COLT45]       = 6;  hud->ammo_reserve[WEAPON_COLT45]       = 36;
    hud->ammo_clip[WEAPON_DESERT_EAGLE] = 6;  hud->ammo_reserve[WEAPON_DESERT_EAGLE] = 24;
    hud->ammo_clip[WEAPON_SAWNOFF]      = 2;  hud->ammo_reserve[WEAPON_SAWNOFF]      = 24;
    hud->ammo_clip[WEAPON_CUNTGUN]      = 2;  hud->ammo_reserve[WEAPON_CUNTGUN]      = 20;
    hud->ammo_clip[WEAPON_CHROMEGUN]    = 6;  hud->ammo_reserve[WEAPON_CHROMEGUN]    = 30;
    hud->ammo_clip[WEAPON_SNIPER]       = 5;  hud->ammo_reserve[WEAPON_SNIPER]       = 25;
}

const char *rdr1_hud_weapon_name(RdrWeaponId id) {
    switch (id) {
        case WEAPON_COLT45:       return "CATTLEMAN REVOLVER";
        case WEAPON_DESERT_EAGLE: return "HIGH POWER PISTOL";
        case WEAPON_SAWNOFF:      return "SAWED-OFF SHOTGUN";
        case WEAPON_CUNTGUN:      return "DOUBLE BARREL";
        case WEAPON_CHROMEGUN:    return "PUMP SHOTGUN";
        case WEAPON_SNIPER:       return "CARCANO RIFLE";
        default:                  return "UNARMED";
    }
}

void rdr1_hud_cycle_weapon(RdrHudState *hud, int dir) {
    int idx = (int)(hud->wheel_open ? hud->wheel_selected : hud->current_weapon);
    idx = (idx + (dir >= 0 ? 1 : -1) + WEAPON_COUNT) % WEAPON_COUNT;
    if (hud->wheel_open) {
        hud->wheel_selected = idx;
    } else {
        hud->current_weapon = (RdrWeaponId)idx;
        hud->wheel_selected = idx;
    }
}

void rdr1_hud_select_weapon(RdrHudState *hud, RdrWeaponId id) {
    if (id >= 0 && id < WEAPON_COUNT) {
        hud->current_weapon = id;
        hud->wheel_selected = id;
    }
}

void rdr1_hud_draw(const RdrHudState *hud) {
    sceGuDisable(GU_TEXTURE_2D);
    sceGuDisable(GU_LIGHTING);
    sceGuDisable(GU_DEPTH_TEST);
    sceGuEnable(GU_BLEND);
    sceGuBlendFunc(GU_ADD, GU_SRC_ALPHA, GU_ONE_MINUS_SRC_ALPHA, 0, 0);

    float bx = 336.0f, by = 216.0f, bw = 128.0f;
    draw_stat_bar(bx, by,      bw, 6.0f, hud->health, COL_HEALTH_RED);
    draw_stat_bar(bx, by + 10, bw, 5.0f, hud->stamina, COL_STAMINA_TAN);
    draw_stat_bar(bx, by + 19, bw, 5.0f,
                  hud->dead_eye, hud->dead_eye_active ? COL_DEADEYE_ACT : COL_DEADEYE_GLD);
    if (hud->on_horse) {
        draw_stat_bar(bx, by + 28, bw, 5.0f, hud->horse_stamina, COL_TEXT_CREAM);
    }

    draw_text(bx, by - 9.0f, 1.0f, COL_TEXT_MUTED,
              hud->dead_eye_active ? "DEAD EYE ACTIVE" : "CORE STATUS");

    const char *wname = rdr1_hud_weapon_name(hud->current_weapon);
    char ammo_buf[24];
    fmt_ammo(ammo_buf, sizeof(ammo_buf),
             hud->ammo_clip[hud->current_weapon],
             hud->ammo_reserve[hud->current_weapon]);

    draw_rect(268.0f, 12.0f, 198.0f, 28.0f, COL_BG_DARK);
    draw_rect(268.0f, 12.0f, 3.0f,   28.0f, COL_FRAME_SEPIA);
    draw_text(276.0f, 16.0f, 1.0f, COL_TEXT_CREAM, wname);
    draw_text(276.0f, 27.0f, 1.0f, COL_DEADEYE_GLD, ammo_buf);

    draw_text(16.0f, 246.0f, 1.0f, COL_TEXT_MUTED,
              hud->on_horse ? "[X] DISMOUNT  [L/R] WEAPON" : "[X] MOUNT/ACT [L/R] WEAPON");
    draw_text(16.0f, 257.0f, 1.0f, COL_TEXT_MUTED,
              "[TRIANGLE] DEAD EYE   [SELECT] WHEEL");

    if (hud->wheel_open) {
        float px = 136.0f, py = 54.0f, pw = 208.0f;
        draw_rect(px - 4.0f, py - 4.0f, pw + 8.0f, WEAPON_COUNT * 22.0f + 22.0f, COL_BG_DARK);
        draw_text(px + 2.0f, py + 2.0f, 1.0f, COL_DEADEYE_GLD, "SELECT WEAPON");

        for (int i = 0; i < WEAPON_COUNT; i++) {
            float iy = py + 16.0f + i * 22.0f;
            int selected = (i == hud->wheel_selected);
            if (selected) {
                draw_rect(px, iy - 2.0f, pw, 18.0f, COL_SEL_BOX);
            }
            char line[40];
            char abuf[16];
            fmt_ammo(abuf, sizeof(abuf), hud->ammo_clip[i], hud->ammo_reserve[i]);
            const char *n = rdr1_hud_weapon_name((RdrWeaponId)i);
            size_t nlen = strlen(n);
            if (nlen > 21) nlen = 21;
            memcpy(line, n, nlen);
            line[nlen] = '\0';

            draw_text(px + 6.0f, iy + 3.0f, 1.0f,
                      selected ? COL_TEXT_CREAM : COL_TEXT_MUTED, line);
            draw_text(px + 150.0f, iy + 3.0f, 1.0f,
                      selected ? COL_DEADEYE_GLD : COL_TEXT_MUTED, abuf);
        }
    }

    sceGuEnable(GU_DEPTH_TEST);
    sceGuEnable(GU_LIGHTING);
}
