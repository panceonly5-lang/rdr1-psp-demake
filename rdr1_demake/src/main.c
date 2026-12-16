#include <pspkernel.h>
#include <pspdisplay.h>
#include <pspctrl.h>
#include <pspgu.h>
#include <pspgum.h>
#include <string.h>

#include "john_marston_lite.h"
#include "tex_marston.h"
#include "cavalo_lite.h"
#include "tex_horse.h"
#include "rdr1_hud.h"

PSP_MODULE_INFO("RDR1_DEMAKE", 0, 1, 0);
PSP_MAIN_THREAD_ATTR(THREAD_ATTR_USER | THREAD_ATTR_VFPU);

#define BUF_WIDTH 512
#define SCR_WIDTH 480
#define SCR_HEIGHT 272

static unsigned int __attribute__((aligned(16))) g_list[262144];

static void setup_gu(void) {
    sceGuInit();
    sceGuStart(GU_DIRECT, g_list);
    sceGuDrawBuffer(GU_PSM_8888, (void *)0, BUF_WIDTH);
    sceGuDispBuffer(SCR_WIDTH, SCR_HEIGHT, (void *)0x88000, BUF_WIDTH);
    sceGuDepthBuffer((void *)0x110000, BUF_WIDTH);

    sceGuOffset(2048 - (SCR_WIDTH / 2), 2048 - (SCR_HEIGHT / 2));
    sceGuViewport(2048, 2048, SCR_WIDTH, SCR_HEIGHT);
    sceGuDepthRange(0xc350, 0x2710);
    sceGuScissor(0, 0, SCR_WIDTH, SCR_HEIGHT);
    sceGuEnable(GU_SCISSOR_TEST);
    sceGuDepthFunc(GU_GEQUAL);
    sceGuEnable(GU_DEPTH_TEST);
    sceGuFrontFace(GU_CW);
    sceGuEnable(GU_CULL_FACE);
    sceGuShadeModel(GU_SMOOTH);
    sceGuEnable(GU_LIGHTING);
    sceGuEnable(GU_LIGHT0);

    ScePspFVector3 ldir = { 0.0f, -0.7f, -0.7f };
    sceGuLight(0, GU_DIRECTIONAL, GU_DIFFUSE | GU_SPECULAR, &ldir);
    sceGuLightColor(0, GU_DIFFUSE, 0xFFE8D8C0);
    sceGuLightColor(0, GU_SPECULAR, 0xFF807060);
    sceGuAmbient(0xFF403830);

    sceGuFinish();
    sceGuSync(0, 0);
    sceDisplayWaitVblankStart();
    sceGuDisplay(GU_TRUE);
}

static void draw_mesh_tex(const PspVert3D *verts, int count,
                          const unsigned int *tex, int tw, int th,
                          ScePspFVector3 pos, float yaw) {
    sceGuEnable(GU_TEXTURE_2D);
    sceGuTexMode(GU_PSM_8888, 0, 0, GU_FALSE);
    sceGuTexImage(0, tw, th, tw, tex);
    sceKernelDcacheWritebackInvalidateRange(tex, (size_t)tw * th * 4);
    sceGuTexFunc(GU_TFX_MODULATE, GU_TCC_RGBA);
    sceGuTexFilter(GU_LINEAR, GU_LINEAR);
    sceGuTexWrap(GU_REPEAT, GU_REPEAT);

    sceGumMatrixMode(GU_MODEL);
    sceGumLoadIdentity();
    sceGumTranslate(&pos);
    sceGumRotateY(yaw);

    sceGumDrawArray(
        GU_TRIANGLES,
        GU_TEXTURE_32BITF | GU_COLOR_8888 | GU_NORMAL_32BITF | GU_VERTEX_32BITF | GU_TRANSFORM_3D,
        count,
        NULL,
        verts
    );
}

int main(void) {
    setup_gu();

    RdrHudState hud;
    rdr1_hud_init(&hud);

    ScePspFVector3 horse_pos = { -1.2f, -1.0f, -6.5f };
    ScePspFVector3 marston_pos = { 1.2f, -1.0f, -6.5f };
    float yaw = 0.0f;
    unsigned int prev_btns = 0;

    sceCtrlSetSamplingCycle(0);
    sceCtrlSetSamplingMode(PSP_CTRL_MODE_ANALOG);

    while (1) {
        SceCtrlData pad;
        sceCtrlReadBufferPositive(&pad, 1);
        unsigned int pressed = pad.Buttons & ~prev_btns;
        prev_btns = pad.Buttons;

        if (pressed & PSP_CTRL_SELECT) {
            hud.wheel_open = !hud.wheel_open;
        }
        if (hud.wheel_open) {
            if (pressed & PSP_CTRL_UP)    rdr1_hud_cycle_weapon(&hud, -1);
            if (pressed & PSP_CTRL_DOWN)  rdr1_hud_cycle_weapon(&hud, +1);
            if (pressed & PSP_CTRL_CROSS) {
                rdr1_hud_select_weapon(&hud, (RdrWeaponId)hud.wheel_selected);
                hud.wheel_open = 0;
            }
        } else {
            if (pressed & PSP_CTRL_LTRIGGER) rdr1_hud_cycle_weapon(&hud, -1);
            if (pressed & PSP_CTRL_RTRIGGER) rdr1_hud_cycle_weapon(&hud, +1);
            if (pressed & PSP_CTRL_TRIANGLE) {
                hud.dead_eye_active = !hud.dead_eye_active;
            }
            if (pressed & PSP_CTRL_CROSS) {
                hud.on_horse = !hud.on_horse;
            }
            if (pressed & PSP_CTRL_SQUARE) {
                int w = hud.current_weapon;
                if (hud.ammo_clip[w] > 0) {
                    hud.ammo_clip[w]--;
                } else if (hud.ammo_reserve[w] > 0) {
                    int reload = (w == WEAPON_SAWNOFF || w == WEAPON_CUNTGUN) ? 2 : 6;
                    if (hud.ammo_reserve[w] < reload) reload = hud.ammo_reserve[w];
                    hud.ammo_clip[w] = reload;
                    hud.ammo_reserve[w] -= reload;
                }
            }
        }

        if (pad.Buttons & PSP_CTRL_LEFT)  yaw -= 0.03f;
        if (pad.Buttons & PSP_CTRL_RIGHT) yaw += 0.03f;

        if (hud.dead_eye_active) {
            hud.dead_eye -= 0.0025f;
            if (hud.dead_eye <= 0.0f) {
                hud.dead_eye = 0.0f;
                hud.dead_eye_active = 0;
            }
        } else if (hud.dead_eye < 1.0f) {
            hud.dead_eye += 0.0008f;
            if (hud.dead_eye > 1.0f) hud.dead_eye = 1.0f;
        }

        sceGuStart(GU_DIRECT, g_list);
        unsigned int clear_col = hud.dead_eye_active ? 0xFF18224A : 0xFF2B231D;
        sceGuClearColor(clear_col);
        sceGuClearDepth(0);
        sceGuClear(GU_COLOR_BUFFER_BIT | GU_DEPTH_BUFFER_BIT);

        sceGumMatrixMode(GU_PROJECTION);
        sceGumLoadIdentity();
        sceGumPerspective(60.0f, 16.0f / 9.0f, 0.2f, 120.0f);

        sceGumMatrixMode(GU_VIEW);
        sceGumLoadIdentity();

        /* Render Kuda */
        draw_mesh_tex(cavalo_g0_lite_verts, CAVALO_G0_LITE_VERT_COUNT,
                      cavalo_horse_d_256x256_tex, CAVALO_HORSE_D_256X256_W, CAVALO_HORSE_D_256X256_H,
                      horse_pos, yaw);

        /* Render John Marston (menempel di atas posisi kuda saat on_horse aktif) */
        ScePspFVector3 jm_pos = marston_pos;
        if (hud.on_horse) {
            jm_pos.x = horse_pos.x;
            jm_pos.y = horse_pos.y + 0.85f;
            jm_pos.z = horse_pos.z;
        }
        draw_mesh_tex(john_marston_g0_lite_verts, JOHN_MARSTON_G0_LITE_VERT_COUNT,
                      john_marston_johnmarston_f0natgta_1024x1024_tex,
                      JOHN_MARSTON_JOHNMARSTON_F0NATGTA_1024X1024_W,
                      JOHN_MARSTON_JOHNMARSTON_F0NATGTA_1024X1024_H,
                      jm_pos, yaw);

        /* Render HUD RDR1 */
        rdr1_hud_draw(&hud);

        sceGuFinish();
        sceGuSync(0, 0);
        sceDisplayWaitVblankStart();
        sceGuSwapBuffers();
    }

    return 0;
}
