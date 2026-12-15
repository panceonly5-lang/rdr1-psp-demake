#include <pspkernel.h>
#include <pspdisplay.h>
#include <pspge.h>
#include <pspgu.h>
#include <pspgum.h>
#include <pspctrl.h>
#include <math.h>
#include <stdlib.h>

PSP_MODULE_INFO("RDR1Demake", 0, 1, 0);
PSP_MAIN_THREAD_ATTR(THREAD_ATTR_USER | THREAD_ATTR_VFPU);

#define BUF_WIDTH 512
#define SCR_WIDTH 480
#define SCR_HEIGHT 272

#define GRID_N 64
#define CELL_SIZE 1.4f
#define VERTEX_COUNT ((GRID_N) * (GRID_N) * 6)
#define PROP_COUNT 20
#define TARGET_COUNT 6
#define BULLET_COUNT 14

typedef struct {
    unsigned int color;
    float x, y, z;
} TerrainVertex;

typedef struct {
    float x, y, z;
    float radius;
    float sx, sy, sz;
    float yaw;
    unsigned int color;
} WorldProp;

typedef struct {
    float x, y, z;
    float vx, vy, vz;
    float yaw;
    float pitch, roll;
    float speed;
    float stride;
} Mount;

typedef struct {
    float x, y, z;
    float vx, vy, vz;
    float pitch, roll;
    float spin_x, spin_z;
    int knocked;
    float hit_flash;
} TargetDummy;

typedef struct {
    int active;
    float x, y, z;
    float vx, vy, vz;
    float life;
} Projectile;

static unsigned int __attribute__((aligned(16))) g_list[262144];
static TerrainVertex __attribute__((aligned(16))) g_terrain[VERTEX_COUNT];
static WorldProp g_props[PROP_COUNT];
static TargetDummy g_targets[TARGET_COUNT];
static Projectile g_bullets[BULLET_COUNT];

static int g_running = 1;
static int g_round_num = 1;

static int exit_callback(int arg1, int arg2, void *common) {
    (void)arg1;
    (void)arg2;
    (void)common;
    g_running = 0;
    return 0;
}

static int callback_thread(SceSize args, void *argp) {
    (void)args;
    (void)argp;
    int cbid = sceKernelCreateCallback("Exit Callback", exit_callback, NULL);
    sceKernelRegisterExitCallback(cbid);
    sceKernelSleepThreadCB();
    return 0;
}

static void setup_callbacks(void) {
    int thid = sceKernelCreateThread("update_thread", callback_thread, 0x11, 0xFA0, 0, NULL);
    if (thid >= 0) {
        sceKernelStartThread(thid, 0, NULL);
    }
}

static float clampf(float v, float lo, float hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static float lerpf(float a, float b, float t) {
    return a + (b - a) * t;
}

static float wrap_angle(float a) {
    while (a > 3.14159265f) a -= 6.2831853f;
    while (a < -3.14159265f) a += 6.2831853f;
    return a;
}

static unsigned int make_abgr(float r, float g, float b) {
    int ir = (int)clampf(r, 0.0f, 255.0f);
    int ig = (int)clampf(g, 0.0f, 255.0f);
    int ib = (int)clampf(b, 0.0f, 255.0f);
    return 0xFF000000 | ((ib & 0xFF) << 16) | ((ig & 0xFF) << 8) | (ir & 0xFF);
}

static float terrain_height(float x, float z) {
    float h1 = sinf(x * 0.10f) * cosf(z * 0.10f) * 3.4f;
    float h2 = sinf(x * 0.045f + 0.6f) * cosf(z * 0.045f - 0.35f) * 4.8f;
    float mesa = expf(-((x - 12.0f) * (x - 12.0f) + (z + 10.0f) * (z + 10.0f)) * 0.0028f) * 3.6f;
    float bowl = -expf(-((x + 13.0f) * (x + 13.0f) + (z - 11.0f) * (z - 11.0f)) * 0.0032f) * 2.8f;
    float ridge = sinf((x * 0.07f) - (z * 0.05f)) * 1.3f;
    return h1 + h2 + mesa + bowl + ridge;
}

static unsigned int height_to_color(float h, int shade_boost) {
    float t = clampf((h + 7.0f) / 15.5f, 0.0f, 1.0f);
    int r = (int)lerpf(96.0f,  212.0f, t) + shade_boost;
    int g = (int)lerpf(64.0f,  158.0f, t) + shade_boost;
    int b = (int)lerpf(42.0f,  104.0f, t) + shade_boost;
    r = (int)clampf((float)r, 0.0f, 255.0f);
    g = (int)clampf((float)g, 0.0f, 255.0f);
    b = (int)clampf((float)b, 0.0f, 255.0f);
    return 0xFF000000 | ((b & 0xFF) << 16) | ((g & 0xFF) << 8) | (r & 0xFF);
}

static void build_terrain_mesh(void) {
    int idx = 0;
    float half = (GRID_N * CELL_SIZE) * 0.5f;

    for (int gz = 0; gz < GRID_N; gz++) {
        for (int gx = 0; gx < GRID_N; gx++) {
            float x0 = gx * CELL_SIZE - half;
            float z0 = gz * CELL_SIZE - half;
            float x1 = x0 + CELL_SIZE;
            float z1 = z0 + CELL_SIZE;

            float y00 = terrain_height(x0, z0);
            float y10 = terrain_height(x1, z0);
            float y01 = terrain_height(x0, z1);
            float y11 = terrain_height(x1, z1);

            int boost1 = (int)clampf(((y00 + y01) - (y10 + y11)) * 18.0f, -20.0f, 20.0f);
            int boost2 = -boost1;

            unsigned int c00_a = height_to_color(y00, boost1);
            unsigned int c01_a = height_to_color(y01, boost1);
            unsigned int c10_a = height_to_color(y10, boost1);

            unsigned int c10_b = height_to_color(y10, boost2);
            unsigned int c01_b = height_to_color(y01, boost2);
            unsigned int c11_b = height_to_color(y11, boost2);

            g_terrain[idx++] = (TerrainVertex){ c00_a, x0, y00, z0 };
            g_terrain[idx++] = (TerrainVertex){ c01_a, x0, y01, z1 };
            g_terrain[idx++] = (TerrainVertex){ c10_a, x1, y10, z0 };

            g_terrain[idx++] = (TerrainVertex){ c10_b, x1, y10, z0 };
            g_terrain[idx++] = (TerrainVertex){ c01_b, x0, y01, z1 };
            g_terrain[idx++] = (TerrainVertex){ c11_b, x1, y11, z1 };
        }
    }

    sceKernelDcacheWritebackInvalidateRange(g_terrain, sizeof(g_terrain));
}

static void init_props(void) {
    float layout[PROP_COUNT][6] = {
        {  7.0f,   5.5f, 2.2f, 1.6f, 1.8f, 0.0f },
        { -8.5f,   7.5f, 2.8f, 2.2f, 2.4f, 0.0f },
        {  9.5f,  -7.5f, 1.8f, 1.4f, 1.8f, 0.0f },
        { -6.5f,  -9.5f, 2.4f, 2.8f, 2.0f, 0.0f },
        { 15.0f,   2.0f, 3.2f, 2.5f, 2.8f, 0.0f },
        {-15.5f,  -3.5f, 2.0f, 1.7f, 1.9f, 0.0f },
        {  2.0f,  16.0f, 2.5f, 2.0f, 2.2f, 0.0f },
        { -2.5f, -16.0f, 2.2f, 1.8f, 2.0f, 0.0f },
        { 11.5f,  11.0f, 0.9f, 4.2f, 0.9f, 1.0f },
        {-12.0f,  12.5f, 0.9f, 3.6f, 0.9f, 1.0f },
        { 12.5f, -13.0f, 0.9f, 4.6f, 0.9f, 1.0f },
        {-13.0f, -12.0f, 0.9f, 3.2f, 0.9f, 1.0f },
        { 22.0f,  -8.0f, 3.4f, 2.6f, 3.0f, 0.0f },
        {-21.0f,   9.0f, 3.0f, 2.4f, 3.2f, 0.0f },
        { 14.0f, -11.0f, 3.6f, 3.0f, 2.6f, 0.0f },
        { 10.5f, -14.5f, 2.5f, 2.1f, 2.4f, 0.0f },
        {-15.0f,  10.0f, 3.2f, 2.5f, 2.8f, 0.0f },
        {-11.0f,  15.5f, 2.3f, 1.9f, 2.1f, 0.0f },
        {  0.0f, -23.0f, 1.0f, 4.4f, 1.0f, 1.0f },
        { 24.0f,  14.0f, 1.0f, 3.8f, 1.0f, 1.0f }
    };

    for (int i = 0; i < PROP_COUNT; i++) {
        float px = layout[i][0];
        float pz = layout[i][1];
        float sx = layout[i][2];
        float sy = layout[i][3];
        float sz = layout[i][4];
        int pillar = (layout[i][5] > 0.5f);
        float gy = terrain_height(px, pz);

        g_props[i].x = px;
        g_props[i].y = gy - 0.3f;
        g_props[i].z = pz;
        g_props[i].sx = sx;
        g_props[i].sy = sy;
        g_props[i].sz = sz;
        g_props[i].radius = ((sx + sz) * 0.25f) + 0.35f;
        g_props[i].yaw = i * 0.63f;
        g_props[i].color = pillar ? 0xFF7A6D5E : ((i % 2 == 0) ? 0xFF5A524A : 0xFF6B6056);
    }
}

static void init_targets(int seed_offset) {
    float coords[TARGET_COUNT][2] = {
        {  5.5f,   9.5f },
        { -9.0f,   3.5f },
        { 12.0f,  -4.0f },
        { -5.0f, -12.5f },
        { 17.5f,   9.0f },
        {-14.0f,  -8.0f }
    };

    for (int i = 0; i < TARGET_COUNT; i++) {
        int idx = (i + seed_offset) % TARGET_COUNT;
        float shift_x = ((seed_offset % 3) - 1) * 1.6f;
        float shift_z = (((seed_offset + 1) % 3) - 1) * 1.6f;
        g_targets[i].x = coords[idx][0] + shift_x;
        g_targets[i].z = coords[idx][1] + shift_z;
        g_targets[i].y = terrain_height(g_targets[i].x, g_targets[i].z);
        g_targets[i].vx = 0.0f;
        g_targets[i].vy = 0.0f;
        g_targets[i].vz = 0.0f;
        g_targets[i].pitch = 0.0f;
        g_targets[i].roll = 0.0f;
        g_targets[i].spin_x = 0.0f;
        g_targets[i].spin_z = 0.0f;
        g_targets[i].knocked = 0;
        g_targets[i].hit_flash = 0.0f;
    }
}

static void spawn_bullet(float sx, float sy, float sz, float dx, float dy, float dz) {
    for (int i = 0; i < BULLET_COUNT; i++) {
        if (!g_bullets[i].active) {
            float spd = 34.0f;
            g_bullets[i].active = 1;
            g_bullets[i].x = sx;
            g_bullets[i].y = sy;
            g_bullets[i].z = sz;
            g_bullets[i].vx = dx * spd;
            g_bullets[i].vy = dy * spd;
            g_bullets[i].vz = dz * spd;
            g_bullets[i].life = 1.2f;
            return;
        }
    }
}

static void draw_box_entity(float px, float py, float pz,
                            float yaw, float pitch, float roll,
                            float sx, float sy, float sz,
                            unsigned int color) {
    typedef struct {
        unsigned int color;
        float x, y, z;
    } BoxVertex;

    static BoxVertex __attribute__((aligned(16))) box[36];
    static int inited = 0;

    if (!inited) {
        float hx = 0.5f, hz = 0.5f;
        float p[8][3] = {
            {-hx, 0.0f, -hz}, { hx, 0.0f, -hz}, { hx, 1.0f, -hz}, {-hx, 1.0f, -hz},
            {-hx, 0.0f,  hz}, { hx, 0.0f,  hz}, { hx, 1.0f,  hz}, {-hx, 1.0f,  hz}
        };
        int quads[6][4] = {
            {0, 3, 2, 1},
            {4, 5, 6, 7},
            {0, 4, 7, 3},
            {1, 2, 6, 5},
            {3, 7, 6, 2},
            {0, 1, 5, 4}
        };
        int k = 0;
        for (int f = 0; f < 6; f++) {
            int a = quads[f][0], b = quads[f][1], c = quads[f][2], d = quads[f][3];
            box[k++] = (BoxVertex){ 0xFFFFFFFF, p[a][0], p[a][1], p[a][2] };
            box[k++] = (BoxVertex){ 0xFFFFFFFF, p[b][0], p[b][1], p[b][2] };
            box[k++] = (BoxVertex){ 0xFFFFFFFF, p[c][0], p[c][1], p[c][2] };

            box[k++] = (BoxVertex){ 0xFFFFFFFF, p[a][0], p[a][1], p[a][2] };
            box[k++] = (BoxVertex){ 0xFFFFFFFF, p[c][0], p[c][1], p[c][2] };
            box[k++] = (BoxVertex){ 0xFFFFFFFF, p[d][0], p[d][1], p[d][2] };
        }
        inited = 1;
    }

    for (int i = 0; i < 36; i++) {
        box[i].color = color;
    }
    sceKernelDcacheWritebackInvalidateRange(box, sizeof(box));

    sceGumMatrixMode(GU_MODEL);
    sceGumLoadIdentity();
    ScePspFVector3 trans = { px, py, pz };
    ScePspFVector3 rot = { pitch, yaw, roll };
    ScePspFVector3 scale = { sx, sy, sz };
    sceGumTranslate(&trans);
    sceGumRotateZYX(&rot);
    sceGumScale(&scale);

    sceGumDrawArray(GU_TRIANGLES, GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_3D, 36, NULL, box);
}

static void draw_horse_mount(const Mount *m) {
    float fx = sinf(m->yaw);
    float fz = cosf(m->yaw);
    float rx = -cosf(m->yaw);
    float rz = sinf(m->yaw);

    float bob = fabsf(sinf(m->stride)) * 0.09f;
    float head_nod = cosf(m->stride) * 0.14f;

    draw_box_entity(m->x, m->y + 0.72f + bob, m->z,
                    m->yaw, m->pitch, m->roll,
                    0.78f, 0.62f, 1.55f, 0xFF4A2E1B);

    float head_x = m->x + fx * 0.88f;
    float head_z = m->z + fz * 0.88f;
    draw_box_entity(head_x, m->y + 1.05f + bob, head_z,
                    m->yaw, m->pitch + 0.35f + head_nod, m->roll,
                    0.36f, 0.58f, 0.48f, 0xFF3A2213);

    float swing1 = sinf(m->stride) * 0.38f;
    float swing2 = -sinf(m->stride) * 0.38f;

    draw_box_entity(m->x + rx * 0.26f + fx * 0.52f + fx * swing1,
                    m->y + 0.05f,
                    m->z + rz * 0.26f + fz * 0.52f + fz * swing1,
                    m->yaw, m->pitch + swing1 * 0.7f, m->roll,
                    0.18f, 0.72f, 0.18f, 0xFF2B180D);
    draw_box_entity(m->x - rx * 0.26f - fx * 0.52f + fx * swing1,
                    m->y + 0.05f,
                    m->z - rz * 0.26f - fz * 0.52f + fz * swing1,
                    m->yaw, m->pitch + swing1 * 0.7f, m->roll,
                    0.18f, 0.72f, 0.18f, 0xFF2B180D);

    draw_box_entity(m->x - rx * 0.26f + fx * 0.52f + fx * swing2,
                    m->y + 0.05f,
                    m->z - rz * 0.26f + fz * 0.52f + fz * swing2,
                    m->yaw, m->pitch + swing2 * 0.7f, m->roll,
                    0.18f, 0.72f, 0.18f, 0xFF2B180D);
    draw_box_entity(m->x + rx * 0.26f - fx * 0.52f + fx * swing2,
                    m->y + 0.05f,
                    m->z + rz * 0.26f - fz * 0.52f + fz * swing2,
                    m->yaw, m->pitch + swing2 * 0.7f, m->roll,
                    0.18f, 0.72f, 0.18f, 0xFF2B180D);
}

static void init_gu(void) {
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
    sceGuShadeModel(GU_FLAT);

    sceGuEnable(GU_FOG);
    sceGuFog(14.0f, 46.0f, 0xFF8CA4B8);

    sceGuFinish();
    sceGuSync(0, 0);

    sceDisplayWaitVblankStart();
    sceGuDisplay(GU_TRUE);
}

int main(void) {
    setup_callbacks();
    init_gu();
    build_terrain_mesh();
    init_props();
    init_targets(0);

    sceCtrlSetSamplingCycle(0);
    sceCtrlSetSamplingMode(PSP_CTRL_MODE_ANALOG);

    float px = 0.0f;
    float py = terrain_height(0.0f, 0.0f);
    float pz = 0.0f;
    float vx = 0.0f, vy = 0.0f, vz = 0.0f;

    float yaw = 0.0f;
    float pitch = 0.0f, roll = 0.0f;
    float spin_x = 0.0f, spin_y = 0.0f, spin_z = 0.0f;

    Mount horse;
    horse.x = 4.5f;
    horse.z = 2.0f;
    horse.y = terrain_height(horse.x, horse.z);
    horse.vx = horse.vy = horse.vz = horse.speed = 0.0f;
    horse.yaw = 0.4f;
    horse.pitch = 0.0f;
    horse.roll = 0.0f;
    horse.stride = 0.0f;

    int mounted = 0;
    float stamina = 100.0f;
    float fire_cooldown = 0.0f;
    float round_reset_timer = 0.0f;

    float head_ox = 0.0f, head_oy = 1.18f, head_oz = 0.0f;
    float limb_ox = 0.0f, limb_oy = 0.45f, limb_oz = 0.0f;

    float stride_phase = 0.0f;
    int ragdoll_mode = 0;
    int grounded = 1;
    unsigned int prev_buttons = 0;

    float cam_yaw = 0.0f;
    float cam_pitch = 0.26f;
    float cam_dist = 7.8f;
    float cam_look_x = px, cam_look_y = py + 1.2f, cam_look_z = pz;

    float fog_r = 184.0f, fog_g = 164.0f, fog_b = 140.0f;
    float fog_near = 14.0f, fog_far = 46.0f;

    unsigned int prev_tick = sceKernelGetSystemTimeLow();

    while (g_running) {
        unsigned int now = sceKernelGetSystemTimeLow();
        float dt = (now - prev_tick) / 1000000.0f;
        prev_tick = now;
        if (dt <= 0.0f) dt = 1.0f / 60.0f;
        if (dt > 0.05f) dt = 0.05f;

        if (fire_cooldown > 0.0f) fire_cooldown -= dt;

        SceCtrlData pad;
        sceCtrlReadBufferPositive(&pad, 1);

        float lx = (pad.Lx - 128) / 128.0f;
        float ly = (pad.Ly - 128) / 128.0f;
        if (fabsf(lx) < 0.15f) lx = 0.0f;
        if (fabsf(ly) < 0.15f) ly = 0.0f;

        int aiming = (pad.Buttons & PSP_CTRL_LTRIGGER) != 0;

        if (aiming) {
            int best_idx = -1;
            float best_d2 = 30.0f * 30.0f;
            for (int i = 0; i < TARGET_COUNT; i++) {
                float dx = g_targets[i].x - px;
                float dz = g_targets[i].z - pz;
                float d2 = dx * dx + dz * dz;
                if (d2 < best_d2) {
                    best_d2 = d2;
                    best_idx = i;
                }
            }
            if (best_idx >= 0) {
                float dx = g_targets[best_idx].x - px;
                float dz = g_targets[best_idx].z - pz;
                float desired_yaw = atan2f(dx, dz);
                float diff = wrap_angle(desired_yaw - cam_yaw);
                cam_yaw = wrap_angle(cam_yaw + diff * clampf(10.0f * dt, 0.0f, 1.0f));
                if (!mounted && !ragdoll_mode) {
                    yaw = cam_yaw;
                }
            }
        } else {
            if (pad.Buttons & PSP_CTRL_LEFT)  cam_yaw = wrap_angle(cam_yaw - 2.1f * dt);
            if (pad.Buttons & PSP_CTRL_RIGHT) cam_yaw = wrap_angle(cam_yaw + 2.1f * dt);
        }

        if (pad.Buttons & PSP_CTRL_UP)    cam_pitch = clampf(cam_pitch - 1.2f * dt, 0.12f, 0.56f);
        if (pad.Buttons & PSP_CTRL_DOWN)  cam_pitch = clampf(cam_pitch + 1.2f * dt, 0.12f, 0.56f);

        unsigned int pressed = pad.Buttons & ~prev_buttons;
        prev_buttons = pad.Buttons;

        int want_shoot = aiming && ((pad.Buttons & PSP_CTRL_RTRIGGER) != 0);
        int sprinting = (!aiming) && ((pad.Buttons & PSP_CTRL_RTRIGGER) != 0) && (stamina > 2.0f);

        if (sprinting) {
            stamina = clampf(stamina - 24.0f * dt, 0.0f, 100.0f);
        } else {
            stamina = clampf(stamina + 16.0f * dt, 0.0f, 100.0f);
        }

        if (want_shoot && fire_cooldown <= 0.0f && !ragdoll_mode) {
            float aim_yaw = mounted ? horse.yaw : cam_yaw;
            float dx = sinf(aim_yaw);
            float dz = cosf(aim_yaw);
            spawn_bullet(px + dx * 0.7f, py + 0.95f, pz + dz * 0.7f, dx, 0.02f, dz);
            fire_cooldown = 0.24f;
        }

        float bound = (GRID_N * CELL_SIZE) * 0.46f;

        if (pressed & PSP_CTRL_SQUARE) {
            if (mounted) {
                mounted = 0;
                float rx = -cosf(horse.yaw);
                float rz = sinf(horse.yaw);
                px = clampf(horse.x + rx * 1.1f, -bound, bound);
                pz = clampf(horse.z + rz * 1.1f, -bound, bound);
                py = terrain_height(px, pz);
                vx = horse.vx * 0.5f;
                vz = horse.vz * 0.5f;
                vy = 2.0f;
                grounded = 0;
            } else if (!ragdoll_mode) {
                float dx = horse.x - px;
                float dz = horse.z - pz;
                if (sqrtf(dx * dx + dz * dz) <= 2.4f) {
                    mounted = 1;
                    yaw = horse.yaw;
                    pitch = 0.0f;
                    roll = 0.0f;
                }
            }
        }

        if (pressed & PSP_CTRL_CIRCLE) {
            if (!ragdoll_mode) {
                ragdoll_mode = 1;
                if (mounted) {
                    mounted = 0;
                    float fx = sinf(horse.yaw);
                    float fz = cosf(horse.yaw);
                    float launch = fmaxf(fabsf(horse.speed) + 4.5f, 7.5f);
                    vx = fx * launch;
                    vz = fz * launch;
                    vy = 5.2f;
                } else {
                    float fwd_x = sinf(cam_yaw);
                    float fwd_z = cosf(cam_yaw);
                    float impulse = sprinting ? 10.5f : 7.0f;
                    vx += fwd_x * impulse;
                    vz += fwd_z * impulse;
                    vy += sprinting ? 5.6f : 4.4f;
                }
                spin_x = 8.2f;
                spin_y = 4.6f;
                spin_z = -6.4f;
                grounded = 0;
            } else {
                ragdoll_mode = 0;
                pitch = 0.0f;
                roll = 0.0f;
                spin_x = spin_y = spin_z = 0.0f;
            }
        }

        if (pressed & PSP_CTRL_TRIANGLE) {
            mounted = 0;
            ragdoll_mode = 0;
            stamina = 100.0f;
            round_reset_timer = 0.0f;
            px = 0.0f;
            pz = 0.0f;
            py = terrain_height(px, pz);
            vx = vy = vz = 0.0f;
            pitch = roll = spin_x = spin_y = spin_z = 0.0f;
            horse.x = 4.5f;
            horse.z = 2.0f;
            horse.y = terrain_height(horse.x, horse.z);
            horse.vx = horse.vy = horse.vz = horse.speed = 0.0f;
            horse.yaw = 0.4f;
            horse.pitch = horse.roll = 0.0f;
            cam_pitch = 0.26f;
            grounded = 1;
            init_targets(g_round_num);
        }

        if (mounted) {
            float turn_input = -lx;
            horse.yaw = wrap_angle(horse.yaw + turn_input * 2.1f * dt);

            float throttle = -ly;
            float max_spd = sprinting ? 16.5f : 10.5f;
            float target_spd = throttle * max_spd;
            float accel = (throttle != 0.0f) ? 8.5f : 6.0f;
            horse.speed = lerpf(horse.speed, target_spd, clampf(accel * dt, 0.0f, 1.0f));

            float hfx = sinf(horse.yaw);
            float hfz = cosf(horse.yaw);
            horse.vx = hfx * horse.speed;
            horse.vz = hfz * horse.speed;

            horse.x = clampf(horse.x + horse.vx * dt, -bound, bound);
            horse.z = clampf(horse.z + horse.vz * dt, -bound, bound);
            horse.y = terrain_height(horse.x, horse.z);

            float h_front = terrain_height(horse.x + hfx * 0.8f, horse.z + hfz * 0.8f);
            float h_back  = terrain_height(horse.x - hfx * 0.8f, horse.z - hfz * 0.8f);
            float slope_pitch = clampf(atan2f(h_front - h_back, 1.6f), -0.35f, 0.35f);
            horse.pitch = lerpf(horse.pitch, slope_pitch + clampf(horse.speed / 28.0f, -0.12f, 0.14f), clampf(10.0f * dt, 0.0f, 1.0f));
            horse.roll  = lerpf(horse.roll, -turn_input * clampf(fabsf(horse.speed) / 10.0f, 0.0f, 1.0f) * 0.16f, clampf(10.0f * dt, 0.0f, 1.0f));

            if (fabsf(horse.speed) > 0.3f) {
                horse.stride += fabsf(horse.speed) * (sprinting ? 1.55f : 1.25f) * dt;
            }

            float horse_r = 0.85f;
            for (int i = 0; i < PROP_COUNT; i++) {
                float dx = horse.x - g_props[i].x;
                float dz = horse.z - g_props[i].z;
                float dist = sqrtf(dx * dx + dz * dz);
                float min_dist = horse_r + g_props[i].radius;
                if (dist < min_dist && horse.y < g_props[i].y + g_props[i].sy) {
                    float nx = (dist > 0.0001f) ? (dx / dist) : 1.0f;
                    float nz = (dist > 0.0001f) ? (dz / dist) : 0.0f;
                    horse.x = clampf(g_props[i].x + nx * min_dist, -bound, bound);
                    horse.z = clampf(g_props[i].z + nz * min_dist, -bound, bound);

                    float impact_spd = fabsf(horse.speed);
                    horse.speed *= -0.35f;
                    if (impact_spd > 7.5f) {
                        mounted = 0;
                        ragdoll_mode = 1;
                        px = horse.x;
                        py = horse.y + 1.2f;
                        pz = horse.z;
                        vx = nx * (impact_spd * 0.85f);
                        vz = nz * (impact_spd * 0.85f);
                        vy = 5.5f;
                        spin_x = 9.0f;
                        spin_y = 5.0f;
                        spin_z = -7.0f;
                        break;
                    }
                }
            }

            if (mounted) {
                px = horse.x;
                py = horse.y + 1.18f + fabsf(sinf(horse.stride)) * 0.09f;
                pz = horse.z;
                vx = horse.vx;
                vz = horse.vz;
                yaw = horse.yaw;
                pitch = horse.pitch;
                roll = horse.roll;
                head_ox = sinf(yaw) * 0.14f;
                head_oy = 0.62f;
                head_oz = cosf(yaw) * 0.14f;
                limb_ox = 0.0f;
                limb_oy = -0.15f;
                limb_oz = 0.0f;
            }
        } else {
            horse.y = terrain_height(horse.x, horse.z);
            horse.pitch = lerpf(horse.pitch, 0.0f, clampf(8.0f * dt, 0.0f, 1.0f));
            horse.roll  = lerpf(horse.roll, 0.0f, clampf(8.0f * dt, 0.0f, 1.0f));
            if (fabsf(horse.speed) > 0.05f) {
                horse.speed *= powf(0.15f, dt);
                horse.x = clampf(horse.x + sinf(horse.yaw) * horse.speed * dt, -bound, bound);
                horse.z = clampf(horse.z + cosf(horse.yaw) * horse.speed * dt, -bound, bound);
                horse.y = terrain_height(horse.x, horse.z);
                horse.stride += fabsf(horse.speed) * 1.2f * dt;
            } else {
                horse.speed = 0.0f;
            }

            float horiz_speed = sqrtf(vx * vx + vz * vz);

            if (!ragdoll_mode) {
                float fwd_x = sinf(cam_yaw);
                float fwd_z = cosf(cam_yaw);
                float right_x = -cosf(cam_yaw);
                float right_z = sinf(cam_yaw);

                float move_fwd = -ly;
                float move_right = lx;

                float wish_x = fwd_x * move_fwd + right_x * move_right;
                float wish_z = fwd_z * move_fwd + right_z * move_right;
                float len = sqrtf(wish_x * wish_x + wish_z * wish_z);
                if (len > 1.0f) {
                    wish_x /= len;
                    wish_z /= len;
                }

                float speed = sprinting ? 10.8f : 6.4f;
                vx = lerpf(vx, wish_x * speed, clampf(9.0f * dt, 0.0f, 1.0f));
                vz = lerpf(vz, wish_z * speed, clampf(9.0f * dt, 0.0f, 1.0f));

                if (!aiming && len > 0.05f) {
                    yaw = atan2f(wish_x, wish_z);
                }

                if ((pressed & PSP_CTRL_CROSS) && grounded) {
                    vy = 7.0f;
                    grounded = 0;
                }

                vy -= 18.5f * dt;
                px += vx * dt;
                py += vy * dt;
                pz += vz * dt;

                float ground_y = terrain_height(px, pz);
                if (py <= ground_y) {
                    py = ground_y;
                    vy = 0.0f;
                    grounded = 1;
                }

                if (grounded && horiz_speed > 0.4f) {
                    stride_phase += horiz_speed * 1.45f * dt;
                } else {
                    stride_phase = lerpf(stride_phase, 0.0f, clampf(10.0f * dt, 0.0f, 1.0f));
                }

                float lean = clampf(horiz_speed / 11.0f, 0.0f, 1.0f) * (sprinting ? 0.24f : 0.11f);
                pitch = lerpf(pitch, lean, clampf(12.0f * dt, 0.0f, 1.0f));
                roll = lerpf(roll, 0.0f, clampf(12.0f * dt, 0.0f, 1.0f));

                float bob = grounded ? fabsf(sinf(stride_phase)) * 0.08f : 0.0f;
                head_ox = lerpf(head_ox, sinf(yaw) * (0.12f + lean * 0.4f), clampf(14.0f * dt, 0.0f, 1.0f));
                head_oy = lerpf(head_oy, 1.16f + bob, clampf(14.0f * dt, 0.0f, 1.0f));
                head_oz = lerpf(head_oz, cosf(yaw) * (0.12f + lean * 0.4f), clampf(14.0f * dt, 0.0f, 1.0f));

                limb_ox = lerpf(limb_ox, -sinf(yaw) * sinf(stride_phase) * 0.25f, clampf(14.0f * dt, 0.0f, 1.0f));
                limb_oy = lerpf(limb_oy, 0.35f + bob * 0.5f, clampf(14.0f * dt, 0.0f, 1.0f));
                limb_oz = lerpf(limb_oz, -cosf(yaw) * sinf(stride_phase) * 0.25f, clampf(14.0f * dt, 0.0f, 1.0f));
            } else {
                float pre_vy = vy;
                vy -= 18.5f * dt;
                px += vx * dt;
                py += vy * dt;
                pz += vz * dt;

                pitch += spin_x * dt;
                roll += spin_z * dt;

                float ground_y = terrain_height(px, pz);
                if (py <= ground_y) {
                    py = ground_y;
                    if (fabsf(vy) > 1.5f) {
                        float hard_fall = (fabsf(pre_vy) > 9.5f) ? 1.25f : 1.0f;
                        vy = -vy * 0.40f * hard_fall;
                        vx *= 0.74f;
                        vz *= 0.74f;
                        spin_x *= 0.72f * hard_fall;
                        spin_z *= 0.72f * hard_fall;
                    } else {
                        vy = 0.0f;
                        vx *= powf(0.14f, dt);
                        vz *= powf(0.14f, dt);
                        spin_x *= powf(0.10f, dt);
                        spin_z *= powf(0.10f, dt);
                    }
                }

                float th_x = -vx * 0.09f + sinf(pitch) * 0.35f;
                float th_y = 0.82f - vy * 0.04f + cosf(roll) * 0.15f;
                float th_z = -vz * 0.09f + cosf(pitch) * 0.35f;
                head_ox = lerpf(head_ox, th_x, clampf(7.5f * dt, 0.0f, 1.0f));
                head_oy = lerpf(head_oy, th_y, clampf(7.5f * dt, 0.0f, 1.0f));
                head_oz = lerpf(head_oz, th_z, clampf(7.5f * dt, 0.0f, 1.0f));

                float tl_x = vx * 0.08f - sinf(roll) * 0.35f;
                float tl_y = 0.28f + sinf(pitch) * 0.15f;
                float tl_z = vz * 0.08f - cosf(roll) * 0.35f;
                limb_ox = lerpf(limb_ox, tl_x, clampf(7.5f * dt, 0.0f, 1.0f));
                limb_oy = lerpf(limb_oy, tl_y, clampf(7.5f * dt, 0.0f, 1.0f));
                limb_oz = lerpf(limb_oz, tl_z, clampf(7.5f * dt, 0.0f, 1.0f));
            }

            float body_r = 0.45f;
            for (int i = 0; i < PROP_COUNT; i++) {
                float dx = px - g_props[i].x;
                float dz = pz - g_props[i].z;
                float dist = sqrtf(dx * dx + dz * dz);
                float min_dist = body_r + g_props[i].radius;
                if (dist < min_dist && py < g_props[i].y + g_props[i].sy) {
                    float nx = (dist > 0.0001f) ? (dx / dist) : 1.0f;
                    float nz = (dist > 0.0001f) ? (dz / dist) : 0.0f;
                    px = g_props[i].x + nx * min_dist;
                    pz = g_props[i].z + nz * min_dist;
                    if (ragdoll_mode) {
                        vx = nx * 6.0f;
                        vz = nz * 6.0f;
                        vy = fmaxf(vy, 3.8f);
                        spin_x += 5.0f;
                        spin_z -= 5.0f;
                    }
                }
            }

            px = clampf(px, -bound, bound);
            pz = clampf(pz, -bound, bound);
        }

        for (int i = 0; i < BULLET_COUNT; i++) {
            if (!g_bullets[i].active) continue;
            g_bullets[i].x += g_bullets[i].vx * dt;
            g_bullets[i].y += g_bullets[i].vy * dt;
            g_bullets[i].z += g_bullets[i].vz * dt;
            g_bullets[i].life -= dt;

            float gy = terrain_height(g_bullets[i].x, g_bullets[i].z);
            if (g_bullets[i].y <= gy || g_bullets[i].life <= 0.0f ||
                fabsf(g_bullets[i].x) > bound || fabsf(g_bullets[i].z) > bound) {
                g_bullets[i].active = 0;
                continue;
            }

            for (int t = 0; t < TARGET_COUNT; t++) {
                float dx = g_bullets[i].x - g_targets[t].x;
                float dz = g_bullets[i].z - g_targets[t].z;
                if ((dx * dx + dz * dz) <= 1.35f &&
                    g_bullets[i].y >= g_targets[t].y - 0.2f &&
                    g_bullets[i].y <= g_targets[t].y + 1.9f) {
                    float blen = sqrtf(g_bullets[i].vx * g_bullets[i].vx + g_bullets[i].vz * g_bullets[i].vz);
                    float bnx = (blen > 0.001f) ? (g_bullets[i].vx / blen) : 0.0f;
                    float bnz = (blen > 0.001f) ? (g_bullets[i].vz / blen) : 1.0f;
                    g_targets[t].knocked = 1;
                    g_targets[t].vx += bnx * 8.5f;
                    g_targets[t].vz += bnz * 8.5f;
                    g_targets[t].vy = fmaxf(g_targets[t].vy, 4.5f);
                    g_targets[t].spin_x = bnz * 9.0f;
                    g_targets[t].spin_z = -bnx * 9.0f;
                    g_targets[t].hit_flash = 0.22f;
                    g_bullets[i].active = 0;
                    break;
                }
            }
        }

        int knocked_count = 0;
        for (int t = 0; t < TARGET_COUNT; t++) {
            if (g_targets[t].hit_flash > 0.0f) {
                g_targets[t].hit_flash -= dt;
            }
            if (g_targets[t].knocked) {
                knocked_count++;
                g_targets[t].vy -= 18.0f * dt;
                g_targets[t].x = clampf(g_targets[t].x + g_targets[t].vx * dt, -bound, bound);
                g_targets[t].z = clampf(g_targets[t].z + g_targets[t].vz * dt, -bound, bound);
                g_targets[t].y += g_targets[t].vy * dt;
                g_targets[t].pitch += g_targets[t].spin_x * dt;
                g_targets[t].roll += g_targets[t].spin_z * dt;

                float gy = terrain_height(g_targets[t].x, g_targets[t].z);
                if (g_targets[t].y <= gy) {
                    g_targets[t].y = gy;
                    if (fabsf(g_targets[t].vy) > 1.2f) {
                        g_targets[t].vy = -g_targets[t].vy * 0.35f;
                        g_targets[t].vx *= 0.70f;
                        g_targets[t].vz *= 0.70f;
                        g_targets[t].spin_x *= 0.65f;
                        g_targets[t].spin_z *= 0.65f;
                    } else {
                        g_targets[t].vy = 0.0f;
                        g_targets[t].vx *= powf(0.15f, dt);
                        g_targets[t].vz *= powf(0.15f, dt);
                        g_targets[t].spin_x *= powf(0.12f, dt);
                        g_targets[t].spin_z *= powf(0.12f, dt);
                    }
                }
            } else {
                g_targets[t].y = terrain_height(g_targets[t].x, g_targets[t].z);
            }
        }

        if (knocked_count == TARGET_COUNT) {
            round_reset_timer += dt;
            if (round_reset_timer >= 2.2f) {
                round_reset_timer = 0.0f;
                g_round_num++;
                init_targets(g_round_num);
            }
        } else {
            round_reset_timer = 0.0f;
        }

        float elev_t = clampf((py + 4.0f) / 10.0f, 0.0f, 1.0f);
        float tgt_r = aiming ? 158.0f : lerpf(184.0f, 198.0f, elev_t);
        float tgt_g = aiming ? 143.0f : lerpf(164.0f, 148.0f, elev_t);
        float tgt_b = aiming ? 117.0f : lerpf(140.0f, 118.0f, elev_t);
        float tgt_near = aiming ? 12.0f : lerpf(14.0f, 16.0f, elev_t);
        float tgt_far = aiming ? 40.0f : lerpf(46.0f, 52.0f, elev_t);

        float fog_smooth = clampf(3.0f * dt, 0.0f, 1.0f);
        fog_r = lerpf(fog_r, tgt_r, fog_smooth);
        fog_g = lerpf(fog_g, tgt_g, fog_smooth);
        fog_b = lerpf(fog_b, tgt_b, fog_smooth);
        fog_near = lerpf(fog_near, tgt_near, fog_smooth);
        fog_far = lerpf(fog_far, tgt_far, fog_smooth);
        unsigned int sky_col = make_abgr(fog_r, fog_g, fog_b);

        float dist_target = aiming ? 6.0f : (mounted ? 9.2f : 7.6f);
        cam_dist = lerpf(cam_dist, dist_target, clampf(6.5f * dt, 0.0f, 1.0f));

        float cam_smooth = clampf(7.5f * dt, 0.0f, 1.0f);
        cam_look_x = lerpf(cam_look_x, px, cam_smooth);
        cam_look_y = lerpf(cam_look_y, py + (ragdoll_mode ? 0.55f : 1.25f), cam_smooth);
        cam_look_z = lerpf(cam_look_z, pz, cam_smooth);

        float horiz_dist = cosf(cam_pitch) * cam_dist;
        float eye_x = cam_look_x - sinf(cam_yaw) * horiz_dist;
        float eye_z = cam_look_z - cosf(cam_yaw) * horiz_dist;
        float eye_y = cam_look_y + sinf(cam_pitch) * cam_dist;

        float eye_ground = terrain_height(eye_x, eye_z) + 0.95f;
        if (eye_y < eye_ground) {
            eye_y = eye_ground;
        }

        sceGuStart(GU_DIRECT, g_list);
        sceGuFog(fog_near, fog_far, sky_col);
        sceGuClearColor(sky_col);
        sceGuClearDepth(0);
        sceGuClear(GU_COLOR_BUFFER_BIT | GU_DEPTH_BUFFER_BIT);

        sceGumMatrixMode(GU_PROJECTION);
        sceGumLoadIdentity();
        sceGumPerspective(aiming ? 50.0f : 60.0f, (float)SCR_WIDTH / (float)SCR_HEIGHT, 0.2f, 95.0f);

        sceGumMatrixMode(GU_VIEW);
        sceGumLoadIdentity();
        ScePspFVector3 eye = { eye_x, eye_y, eye_z };
        ScePspFVector3 center = { cam_look_x, cam_look_y, cam_look_z };
        ScePspFVector3 up = { 0.0f, 1.0f, 0.0f };
        sceGumLookAt(&eye, &center, &up);

        sceGumMatrixMode(GU_MODEL);
        sceGumLoadIdentity();
        sceGumDrawArray(GU_TRIANGLES, GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_3D,
                        VERTEX_COUNT, NULL, g_terrain);

        for (int i = 0; i < PROP_COUNT; i++) {
            draw_box_entity(g_props[i].x, g_props[i].y, g_props[i].z,
                            g_props[i].yaw, 0.0f, 0.0f,
                            g_props[i].sx, g_props[i].sy, g_props[i].sz,
                            g_props[i].color);
        }

        for (int t = 0; t < TARGET_COUNT; t++) {
            unsigned int tcol = (g_targets[t].hit_flash > 0.0f) ? 0xFF60E0FF :
                                (g_targets[t].knocked ? 0xFF5A4A42 : 0xFF3D5C8A);
            draw_box_entity(g_targets[t].x, g_targets[t].y + 0.2f, g_targets[t].z,
                            0.0f, g_targets[t].pitch, g_targets[t].roll,
                            0.72f, 1.35f, 0.45f, tcol);
        }

        for (int i = 0; i < BULLET_COUNT; i++) {
            if (g_bullets[i].active) {
                draw_box_entity(g_bullets[i].x, g_bullets[i].y, g_bullets[i].z,
                                cam_yaw, 0.0f, 0.0f,
                                0.14f, 0.14f, 0.45f, 0xFF50D8FF);
            }
        }

        draw_horse_mount(&horse);

        float torso_y = mounted ? (py - 0.18f) : (py + 0.35f);
        unsigned int torso_col = ragdoll_mode ? 0xFF3A48C8 : (sprinting ? 0xFF3D3732 : 0xFF2B2A29);
        draw_box_entity(px, torso_y, pz, yaw, pitch, roll, 0.64f, 0.82f, 0.42f, torso_col);

        if (!mounted) {
            draw_box_entity(px + limb_ox, py + limb_oy, pz + limb_oz,
                            yaw, pitch * 0.8f + sinf(stride_phase) * 0.45f, roll,
                            0.50f, 0.42f, 0.36f, 0xFF4A423B);
        }

        draw_box_entity(px + head_ox, py + head_oy, pz + head_oz,
                        yaw, pitch * 1.25f, roll * 1.25f,
                        0.32f, 0.32f, 0.32f, 0xFFE0B070);

        sceGuFinish();
        sceGuSync(0, 0);

        sceDisplayWaitVblankStart();
        sceGuSwapBuffers();
    }

    sceGuTerm();
    sceKernelExitGame();
    return 0;
}
