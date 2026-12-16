#ifndef RDR1_HUD_H
#define RDR1_HUD_H

#include <pspgu.h>

typedef enum {
    WEAPON_COLT45 = 0,
    WEAPON_DESERT_EAGLE,
    WEAPON_SAWNOFF,
    WEAPON_CUNTGUN,
    WEAPON_CHROMEGUN,
    WEAPON_SNIPER,
    WEAPON_COUNT
} RdrWeaponId;

typedef struct {
    RdrWeaponId current_weapon;
    int ammo_clip[WEAPON_COUNT];
    int ammo_reserve[WEAPON_COUNT];
    float health;
    float stamina;
    float dead_eye;
    float horse_stamina;
    int dead_eye_active;
    int on_horse;
    int wheel_open;
    int wheel_selected;
} RdrHudState;

void rdr1_hud_init(RdrHudState *hud);
void rdr1_hud_cycle_weapon(RdrHudState *hud, int dir);
void rdr1_hud_select_weapon(RdrHudState *hud, RdrWeaponId id);
const char *rdr1_hud_weapon_name(RdrWeaponId id);
void rdr1_hud_draw(const RdrHudState *hud);

#endif
