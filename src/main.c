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
#define PROP_COUNT 38
#define TARGET_COUNT 6
#define BULLET_COUNT 20
#define MAX_MARKS 4

typedef struct {
    unsigned int color;
    float x, y, z;
} TerrainVertex;

typedef struct {
    float x, y, z;
    float radius;
    float sx, sy, sz;
    float yaw;
    int is_cover;
    int is_wall;
    unsigned int color;
} WorldProp;

typedef struct {
    float x, y, z;
    float vx, vy, vz;
    float yaw;
    float pitch, roll;
    float speed;
    float push_time;
    float braking;
    float stride;
} Mount;

typedef struct {
    float x, y, z;
    float vx, vy, vz;
    float pitch, roll;
    float spin_x, spin_z;
    int knocked;
    int marked;
    float hit_flash;
} TargetDummy;

typedef struct {
    int active;
    float x, y, z;
    float prev_x, prev_y, prev_z;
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

/* Flatten ground gently around New Austin town pocket (x: 10..22, z: 8..20) so buildings sit cleanly */
static float town_flatten_factor(float x, float z) {
    float dx = (x - 16.0f) / 7.5f;
    float dz = (z - 14.0f) / 7.5f;
    return clampf(expf(-(dx * dx + dz * dz) * 1.4f), 0.0f, 1.0f);
}

static float terrain_height(float x, float z) {
    float h1 = sinf(x * 0.10f) * cosf(z * 0.10f) * 3.0f;
    float h2 = sinf(x * 0.045f + 0.6f) * cosf(z * 0.045f - 0.35f) * 4.2f;
    float mesa = expf(-((x - 13.0f) * (x - 13.0f) + (z + 11.0f) * (z + 11.0f)) * 0.0030f) * 4.2f;
    float bowl = -expf(-((x + 13.0f) * (x + 13.0f) + (z - 12.0f) * (z - 12.0f)) * 0.0032f) * 3.0f;
    float ridge = sinf((x * 0.07f) - (z * 0.05f)) * 1.1f;

    float raw_h = h1 + h2 + mesa + bowl + ridge;
    float tf = town_flatten_factor(x, z);
    float town_pad_y = 0.6f;
    return lerpf(raw_h, town_pad_y, tf);
}

/* Dirt trails linking center to Mesa (NE), Hollow (SW), and New Austin Town (SE) */
static float trail_factor(float x, float z) {
    float d_mesa = fabsf((z + 0.85f * x) - sinf(x * 0.14f) * 1.8f);
    float t_mesa = (x >= -2.0f && x <= 22.0f) ? expf(-(d_mesa * d_mesa) * 0.14f) : 0.0f;

    float d_hollow = fabsf((z - 0.90f * x) - cosf(z * 0.14f) * 1.8f);
    float t_hollow = (x <= 2.0f && x >= -22.0f) ? expf(-(d_hollow * d_hollow) * 0.14f) : 0.0f;

    float d_town = fabsf((z - 0.88f * x) - sinf(x * 0.12f) * 1.2f);
    float t_town = (x >= -1.0f && x <= 22.0f && z >= -1.0f && z <= 20.0f) ? expf(-(d_town * d_town) * 0.16f) : 0.0f;

    return clampf(t_mesa + t_hollow + t_town, 0.0f, 1.0f);
}

static unsigned int world_point_color(float x, float z, float h, int shade_boost) {
    float t = clampf((h + 7.0f) / 15.5f, 0.0f, 1.0f);
    float mesa_w = clampf(((x - 5.0f) - (z + 2.0f)) * 0.06f, 0.0f, 1.0f);
    float hollow_w = clampf(((-x - 5.0f) + (z - 2.0f)) * 0.06f, 0.0f, 1.0f);
    float town_w = town_flatten_factor(x, z);
    float trail = trail_factor(x, z);

    float base_r = lerpf(98.0f,  208.0f, t);
    float base_g = lerpf(66.0f,  156.0f, t);
    float base_b = lerpf(44.0f,  104.0f, t);

    base_r = lerpf(base_r, 218.0f, mesa_w * 0.45f);
    base_g = lerpf(base_g, 134.0f, mesa_w * 0.45f);
    base_b = lerpf(base_b,  86.0f, mesa_w * 0.45f);

    base_r = lerpf(base_r,  92.0f, hollow_w * 0.42f);
    base_g = lerpf(base_g,  88.0f, hollow_w * 0.42f);
    base_b = lerpf(base_b,  84.0f, hollow_w * 0.42f);

    /* Dusty New Austin town ground */
    base_r = lerpf(base_r, 196.0f, town_w * 0.40f);
    base_g = lerpf(base_g, 152.0f, town_w * 0.40f);
    base_b = lerpf(base_b, 106.0f, town_w * 0.40f);

    /* Packed road highlight */
    base_r = lerpf(base_r, 224.0f, trail * 0.36f);
    base_g = lerpf(base_g, 182.0f, trail * 0.36f);
    base_b = lerpf(base_b, 132.0f, trail * 0.36f);

    int r = (int)(base_r + shade_boost);
    int g = (int)(base_g + shade_boost);
    int b = (int)(base_b + shade_boost);
    return make_abgr((float)r, (float)g, (float)b);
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

            unsigned int c00_a = world_point_color(x0, z0, y00, boost1);
            unsigned int c10_a = world_point_color(x1, z0, y10, boost1);
            unsigned int c01_a = world_point_color(x0, z1, y01, boost1);

            unsigned int c10_b = world_point_color(x1, z0, y10, boost2);
            unsigned int c11_b = world_point_color(x1, z1, y11, boost2);
            unsigned int c01_b = world_point_color(x0, z1, y01, boost2);

            /* Counter-clockwise when viewed from +Y so top faces are never culled */
            g_terrain[idx++] = (TerrainVertex){ c00_a, x0, y00, z0 };
            g_terrain[idx++] = (TerrainVertex){ c10_a, x1, y10, z0 };
            g_terrain[idx++] = (TerrainVertex){ c01_a, x0, y01, z1 };

            g_terrain[idx++] = (TerrainVertex){ c10_b, x1, y10, z0 };
            g_terrain[idx++] = (TerrainVertex){ c11_b, x1, y11, z1 };
            g_terrain[idx++] = (TerrainVertex){ c01_b, x0, y01, z1 };
        }
    }

    sceKernelDcacheWritebackInvalidateRange(g_terrain, sizeof(g_terrain));
}

static void init_props(void) {
    /* { x, z, sx, sy, sz, is_cover, is_wall, yaw, color } */
    float layout[PROP_COUNT][9] = {
        /* 0..7: Badlands / Mesa / Hollow cover & walls */
        {  7.0f,   5.5f, 2.6f, 2.1f, 2.0f, 1.0f, 0.0f,  0.4f, 0xFF535E68 },
        { -8.5f,   7.5f, 4.4f, 2.2f, 1.1f, 1.0f, 1.0f,  0.0f, 0xFF6B5A4C },
        {  9.5f,  -7.5f, 2.2f, 1.35f,1.8f, 1.0f, 0.0f, -0.3f, 0xFF636B70 },
        { -6.5f,  -9.5f, 2.7f, 2.9f, 2.2f, 1.0f, 0.0f,  0.8f, 0xFF535E68 },
        { 15.0f,   2.0f, 1.2f, 2.5f, 4.6f, 1.0f, 1.0f,  0.0f, 0xFF6B5A4C },
        {-15.5f,  -3.5f, 2.4f, 1.4f, 2.0f, 1.0f, 0.0f,  0.2f, 0xFF636B70 },
        {  2.0f,  16.0f, 4.2f, 1.5f, 1.1f, 1.0f, 1.0f,  0.0f, 0xFF6B5A4C },
        { -2.5f, -16.0f, 2.3f, 1.3f, 1.9f, 1.0f, 0.0f, -0.5f, 0xFF636B70 },

        /* 8..11: Pillars */
        { 11.5f,  11.0f, 1.2f, 4.2f, 1.2f, 1.0f, 0.0f,  0.0f, 0xFF535E68 },
        {-12.0f,  12.5f, 1.2f, 3.6f, 1.2f, 1.0f, 0.0f,  0.0f, 0xFF535E68 },
        { 12.5f, -13.0f, 1.2f, 4.6f, 1.2f, 1.0f, 0.0f,  0.0f, 0xFF535E68 },
        {-13.0f, -12.0f, 1.2f, 3.2f, 1.2f, 1.0f, 0.0f,  0.0f, 0xFF535E68 },

        /* 12..19: Outpost & rocks */
        { 22.0f,  -8.0f, 3.4f, 2.6f, 3.0f, 0.0f, 0.0f,  0.3f, 0xFF5A524A },
        {-21.0f,   9.0f, 3.0f, 2.4f, 3.2f, 0.0f, 0.0f, -0.4f, 0xFF5A524A },
        { 14.0f, -11.0f, 3.6f, 3.0f, 2.6f, 0.0f, 0.0f,  0.1f, 0xFF5A524A },
        { 10.5f, -14.5f, 2.5f, 2.1f, 2.4f, 1.0f, 0.0f,  0.5f, 0xFF535E68 },
        {-15.0f,  10.0f, 3.2f, 2.5f, 2.8f, 0.0f, 0.0f, -0.2f, 0xFF5A524A },
        {-11.0f,  15.5f, 2.3f, 1.4f, 2.1f, 1.0f, 0.0f,  0.7f, 0xFF636B70 },
        {  0.0f, -23.0f, 4.8f, 2.4f, 1.2f, 1.0f, 1.0f,  0.0f, 0xFF6B5A4C },
        { 24.0f,  14.0f, 1.3f, 3.8f, 1.3f, 1.0f, 0.0f,  0.0f, 0xFF535E68 },

        /* 20..25: Distant horizon landmarks */
        { 28.0f, -24.0f, 5.5f, 9.5f, 5.5f, 0.0f, 0.0f,  0.2f, 0xFF474E6A },
        {-27.0f,  25.0f, 5.0f, 8.5f, 5.0f, 0.0f, 0.0f, -0.3f, 0xFF4F463E },
        {-28.0f, -25.0f, 4.5f, 7.5f, 4.5f, 0.0f, 0.0f,  0.5f, 0xFF4F463E },
        { 29.0f,  24.0f, 4.2f, 7.0f, 4.2f, 0.0f, 0.0f, -0.2f, 0xFF474E6A },
        { 18.0f, -26.0f, 3.2f, 6.2f, 3.2f, 0.0f, 0.0f,  0.1f, 0xFF474E6A },
        {-19.0f,  26.0f, 3.0f, 6.0f, 3.0f, 0.0f, 0.0f,  0.4f, 0xFF4F463E },

        /* 26..37: New Austin frontier town pocket (x: 11..21, z: 9..19) */
        { 12.2f,  10.2f, 3.4f, 3.1f, 3.2f, 0.0f, 0.0f,  0.0f, 0xFF4C3422 }, /* Saloon / Store block */
        { 12.2f,  10.2f, 3.6f, 0.55f,3.4f, 0.0f, 0.0f,  0.0f, 0xFF332216 }, /* False-front / roof cap */
        { 12.5f,  16.8f, 3.8f, 2.7f, 3.0f, 0.0f, 0.0f,  0.0f, 0xFF5A3D28 }, /* Ranch / Sheriff building */
        { 18.8f,  10.5f, 3.2f, 2.9f, 3.4f, 0.0f, 0.0f,  0.0f, 0xFF523824 }, /* General store block */
        { 19.2f,  16.5f, 3.5f, 2.5f, 3.2f, 0.0f, 0.0f,  0.0f, 0xFF473020 }, /* Barn / shed block */
        { 20.6f,  13.5f, 1.4f, 6.8f, 1.4f, 0.0f, 0.0f,  0.0f, 0xFF3A271A }, /* Town clock/water tower */
        { 14.5f,  12.4f, 2.4f, 1.25f,0.75f,1.0f, 1.0f,  0.0f, 0xFF6E533B }, /* Low street cover fence/trough */
        { 17.2f,  15.2f, 2.4f, 1.25f,0.75f,1.0f, 1.0f,  0.0f, 0xFF6E533B }, /* Opposite street cover */
        { 14.2f,   9.4f, 2.2f, 1.35f,0.80f,1.0f, 1.0f,  0.0f, 0xFF6E533B }, /* North town porch cover */
        { 17.6f,  17.8f, 2.2f, 1.35f,0.80f,1.0f, 1.0f,  0.0f, 0xFF6E533B }, /* South town porch cover */
        { 10.6f,  13.5f, 1.1f, 3.4f, 1.1f, 1.0f, 0.0f,  0.0f, 0xFF535E68 }, /* West entrance pillar */
        { 15.8f,  19.2f, 3.6f, 1.4f, 1.0f, 1.0f, 1.0f,  0.0f, 0xFF6B5A4C }  /* South town wall */
    };

    for (int i = 0; i < PROP_COUNT; i++) {
        float px = layout[i][0];
        float pz = layout[i][1];
        float sx = layout[i][2];
        float sy = layout[i][3];
        float sz = layout[i][4];
        int cov = (layout[i][5] > 0.5f);
        int wall = (layout[i][6] > 0.5f);
        float yaw = layout[i][7];
        unsigned int col = (unsigned int)layout[i][8];

        float gy = terrain_height(px, pz);
        float base_y = gy - 0.25f;
        /* Roof cap sits on top of prop 26 */
        if (i == 27) {
            base_y = terrain_height(layout[26][0], layout[26][1]) + layout[26][3] - 0.25f;
        }

        g_props[i].x = px;
        g_props[i].y = base_y;
        g_props[i].z = pz;
        g_props[i].sx = sx;
        g_props[i].sy = sy;
        g_props[i].sz = sz;
        g_props[i].radius = ((sx + sz) * 0.25f) + 0.35f;
        g_props[i].yaw = yaw;
        g_props[i].is_cover = cov;
        g_props[i].is_wall = wall;
        g_props[i].color = col;
    }
}

static void init_targets(int seed_offset) {
    float coords[TARGET_COUNT][2] = {
        { 15.6f,  11.2f }, /* Inside New Austin street */
        { 16.2f,  16.4f }, /* South New Austin street */
        { -9.0f,   3.5f }, /* Hollow */
        { 12.0f,  -4.0f }, /* Mesa slope */
        { -5.0f, -12.5f }, /* North ridge */
        { -14.0f, -8.0f }  /* West badlands */
    };

    for (int i = 0; i < TARGET_COUNT; i++) {
        int idx = (i + seed_offset) % TARGET_COUNT;
        float shift_x = ((seed_offset % 3) - 1) * 1.1f;
        float shift_z = (((seed_offset + 1) % 3) - 1) * 1.1f;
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
        g_targets[i].marked = 0;
        g_targets[i].hit_flash = 0.0f;
    }
}

static void clear_marks(void) {
    for (int i = 0; i < TARGET_COUNT; i++) {
        g_targets[i].marked = 0;
    }
}

static void spawn_bullet(float sx, float sy, float sz, float dx, float dy, float dz, float spd) {
    for (int i = 0; i < BULLET_COUNT; i++) {
        if (!g_bullets[i].active) {
            float len = sqrtf(dx * dx + dy * dy + dz * dz);
            if (len < 0.0001f) len = 1.0f;
            g_bullets[i].active = 1;
            g_bullets[i].x = sx;
            g_bullets[i].y = sy;
            g_bullets[i].z = sz;
            g_bullets[i].prev_x = sx;
            g_bullets[i].prev_y = sy;
            g_bullets[i].prev_z = sz;
            g_bullets[i].vx = (dx / len) * spd;
            g_bullets[i].vy = (dy / len) * spd;
            g_bullets[i].vz = (dz / len) * spd;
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
        /* Outward-facing CCW triangles for right-handed box */
        int quads[6][4] = {
            {0, 3, 2, 1}, /* -Z back */
            {4, 5, 6, 7}, /* +Z front */
            {0, 4, 7, 3}, /* -X left */
            {1, 2, 6, 5}, /* +X right */
            {3, 7, 6, 2}, /* +Y top */
            {0, 1, 5, 4}  /* -Y bottom */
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

static void draw_bullet_tracer(const Projectile *b) {
    float dx = b->x - b->prev_x;
    float dy = b->y - b->prev_y;
    float dz = b->z - b->prev_z;
    float len = sqrtf(dx * dx + dy * dy + dz * dz);
    if (len < 0.05f) len = 0.05f;

    float yaw = atan2f(dx, dz);
    float horiz = sqrtf(dx * dx + dz * dz);
    float pitch = -atan2f(dy, horiz);
    float mid_x = (b->x + b->prev_x) * 0.5f;
    float mid_y = (b->y + b->prev_y) * 0.5f;
    float mid_z = (b->z + b->prev_z) * 0.5f;

    draw_box_entity(mid_x, mid_y, mid_z,
                    yaw, pitch, 0.0f,
                    0.07f, 0.07f, clampf(len, 0.4f, 2.2f), 0xFF70EEFF);
}

static void draw_horse_mount(const Mount *m) {
    float fx = sinf(m->yaw);
    float fz = cosf(m->yaw);
    float rx = -cosf(m->yaw);
    float rz = sinf(m->yaw);

    float spd_ratio = clampf(fabsf(m->speed) / 16.0f, 0.0f, 1.0f);
    float bob = fabsf(sinf(m->stride)) * (0.04f + spd_ratio * 0.07f);
    float head_nod = cosf(m->stride) * (0.06f + spd_ratio * 0.12f) - m->braking * 0.24f;

    draw_box_entity(m->x, m->y + 0.72f + bob, m->z,
                    m->yaw, m->pitch, m->roll,
                    0.78f, 0.62f, 1.55f, 0xFF4A2E1B);

    float head_x = m->x + fx * 0.88f;
    float head_z = m->z + fz * 0.88f;
    draw_box_entity(head_x, m->y + 1.05f + bob - m->braking * 0.08f, head_z,
                    m->yaw, m->pitch + 0.32f + head_nod, m->roll,
                    0.36f, 0.58f, 0.48f, 0xFF3A2213);

    float amp = 0.18f + spd_ratio * 0.26f;
    float swing1 = sinf(m->stride) * amp;
    float swing2 = -sinf(m->stride) * amp;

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

static void draw_john_marston(float px, float py, float pz,
                               float yaw, float pitch, float roll,
                               float stride_phase, float speed_ratio,
                               int mounted, int aiming, int dead_eye_active,
                               int sprinting, int in_cover, int peeking,
                               int ragdoll, float vx, float vy, float vz,
                               float peek_x, float peek_z) {
    float fx = sinf(yaw);
    float fz = cosf(yaw);
    float rx = -cosf(yaw);
    float rz = sinf(yaw);

    float draw_x = px + peek_x * 0.55f;
    float draw_z = pz + peek_z * 0.55f;
    float crouch_drop = (in_cover && !peeking && !mounted && !ragdoll) ? -0.22f : 0.0f;
    float bob = (!mounted && !ragdoll) ? (fabsf(sinf(stride_phase)) * 0.05f * speed_ratio) : 0.0f;

    float hip_y = mounted ? (py - 0.24f) : (py + 0.52f + crouch_drop + bob);

    unsigned int col_hat_brim  = 0xFF1A1715;
    unsigned int col_hat_crown = 0xFF24201D;
    unsigned int col_skin      = dead_eye_active ? 0xFFC8D6E8 : 0xFF78A8D8;
    unsigned int col_shirt     = 0xFFD4D8DC;
    unsigned int col_vest      = ragdoll ? 0xFF3A48C8 : (sprinting ? 0xFF2B2724 : 0xFF1F1D1B);
    unsigned int col_pants     = 0xFF262321;
    unsigned int col_gun       = 0xFF5A6066;

    /* --- LEGS --- */
    float leg_swing = sinf(stride_phase) * (0.22f + speed_ratio * 0.42f);
    float l_leg_x = draw_x - rx * 0.14f;
    float l_leg_z = draw_z - rz * 0.14f;
    float r_leg_x = draw_x + rx * 0.14f;
    float r_leg_z = draw_z + rz * 0.14f;

    float l_leg_pitch = pitch;
    float r_leg_pitch = pitch;
    float l_leg_roll  = roll;
    float r_leg_roll  = roll;
    float leg_y = hip_y - 0.48f;

    if (mounted) {
        l_leg_x = draw_x - rx * 0.44f + fx * 0.05f;
        l_leg_z = draw_z - rz * 0.44f + fz * 0.05f;
        r_leg_x = draw_x + rx * 0.44f + fx * 0.05f;
        r_leg_z = draw_z + rz * 0.44f + fz * 0.05f;
        leg_y = hip_y - 0.36f;
        l_leg_pitch = pitch + 0.55f;
        r_leg_pitch = pitch + 0.55f;
        l_leg_roll = roll - 0.25f;
        r_leg_roll = roll + 0.25f;
    } else if (ragdoll) {
        l_leg_x += -vx * 0.06f;
        l_leg_z += -vz * 0.06f;
        r_leg_x +=  vx * 0.06f;
        r_leg_z +=  vz * 0.06f;
        leg_y = hip_y - 0.35f - vy * 0.02f;
        l_leg_pitch = pitch + 0.75f;
        r_leg_pitch = pitch - 0.65f;
    } else if (!in_cover || peeking) {
        l_leg_x += fx * leg_swing;
        l_leg_z += fz * leg_swing;
        r_leg_x -= fx * leg_swing;
        r_leg_z -= fz * leg_swing;
        l_leg_pitch = pitch + leg_swing * 1.15f;
        r_leg_pitch = pitch - leg_swing * 1.15f;
    }

    draw_box_entity(l_leg_x, leg_y, l_leg_z, yaw, l_leg_pitch, l_leg_roll,
                    0.18f, 0.50f, 0.20f, col_pants);
    draw_box_entity(r_leg_x, leg_y, r_leg_z, yaw, r_leg_pitch, r_leg_roll,
                    0.18f, 0.50f, 0.20f, col_pants);

    /* --- TORSO --- */
    float torso_pitch = pitch + (sprinting ? 0.14f : 0.0f) + ((in_cover && !peeking) ? 0.28f : 0.0f);
    float lean_fwd = sinf(torso_pitch) * 0.26f;
    float torso_x = draw_x + fx * lean_fwd;
    float torso_y = hip_y + 0.02f;
    float torso_z = draw_z + fz * lean_fwd;

    draw_box_entity(torso_x + fx * 0.03f, torso_y + 0.02f, torso_z + fz * 0.03f,
                    yaw, torso_pitch, roll,
                    0.40f, 0.54f, 0.24f, col_shirt);
    draw_box_entity(torso_x, torso_y, torso_z,
                    yaw, torso_pitch, roll,
                    0.50f, 0.58f, 0.28f, col_vest);

    /* --- ARMS --- */
    float shoulder_y = torso_y + 0.46f * cosf(torso_pitch);
    float shoulder_fwd = 0.46f * sinf(torso_pitch);
    float l_arm_x = torso_x - rx * 0.31f + fx * shoulder_fwd;
    float l_arm_z = torso_z - rz * 0.31f + fz * shoulder_fwd;
    float r_arm_x = torso_x + rx * 0.31f + fx * shoulder_fwd;
    float r_arm_z = torso_z + rz * 0.31f + fz * shoulder_fwd;

    float l_arm_pitch = torso_pitch - leg_swing * 0.85f;
    float r_arm_pitch = torso_pitch + leg_swing * 0.85f;
    float arm_y = shoulder_y - 0.42f;

    if (ragdoll) {
        l_arm_x += -rx * 0.12f - vx * 0.05f;
        l_arm_z += -rz * 0.12f - vz * 0.05f;
        r_arm_x +=  rx * 0.12f + vx * 0.05f;
        r_arm_z +=  rz * 0.12f + vz * 0.05f;
        arm_y = shoulder_y - 0.25f;
        l_arm_pitch = torso_pitch - 1.1f;
        r_arm_pitch = torso_pitch + 0.9f;
    } else if (aiming || dead_eye_active) {
        r_arm_x = torso_x + rx * 0.24f + fx * (shoulder_fwd + 0.24f);
        r_arm_z = torso_z + rz * 0.24f + fz * (shoulder_fwd + 0.24f);
        arm_y = shoulder_y - 0.12f;
        r_arm_pitch = 1.38f;
        l_arm_pitch = torso_pitch + 0.20f;

        float gun_x = r_arm_x + fx * 0.28f;
        float gun_y = arm_y + 0.16f;
        float gun_z = r_arm_z + fz * 0.28f;
        draw_box_entity(gun_x, gun_y, gun_z, yaw, 0.0f, roll,
                        0.06f, 0.08f, 0.28f, col_gun);
    } else {
        l_arm_x -= fx * leg_swing * 0.55f;
        l_arm_z -= fz * leg_swing * 0.55f;
        r_arm_x += fx * leg_swing * 0.55f;
        r_arm_z += fz * leg_swing * 0.55f;
    }

    draw_box_entity(l_arm_x, arm_y, l_arm_z, yaw, l_arm_pitch, roll,
                    0.15f, 0.44f, 0.16f, col_vest);
    draw_box_entity(r_arm_x, arm_y, r_arm_z, yaw, r_arm_pitch, roll,
                    0.15f, 0.44f, 0.16f, col_vest);

    /* --- HEAD & COWBOY HAT --- */
    float neck_y = torso_y + 0.58f * cosf(torso_pitch);
    float neck_fwd = 0.58f * sinf(torso_pitch);
    float head_x = torso_x + fx * neck_fwd;
    float head_y = neck_y + 0.02f;
    float head_z = torso_z + fz * neck_fwd;

    if (ragdoll) {
        head_x += -vx * 0.05f;
        head_z += -vz * 0.05f;
        head_y = neck_y + 0.05f;
    }

    draw_box_entity(head_x, head_y, head_z, yaw, torso_pitch * 0.8f, roll,
                    0.26f, 0.28f, 0.26f, col_skin);

    float hat_base_y = head_y + 0.27f;
    draw_box_entity(head_x, hat_base_y, head_z, yaw, torso_pitch * 0.8f, roll,
                    0.56f, 0.05f, 0.58f, col_hat_brim);
    draw_box_entity(head_x, hat_base_y + 0.04f, head_z, yaw, torso_pitch * 0.8f, roll,
                    0.24f, 0.14f, 0.28f, col_hat_crown);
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
    sceGuFog(14.0f, 48.0f, 0xFF8CA4B8);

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
    float spin_x = 0.0f, spin_z = 0.0f;

    Mount horse;
    horse.x = 4.5f;
    horse.z = 2.0f;
    horse.y = terrain_height(horse.x, horse.z);
    horse.vx = horse.vy = horse.vz = horse.speed = 0.0f;
    horse.push_time = 0.0f;
    horse.braking = 0.0f;
    horse.yaw = 0.4f;
    horse.pitch = 0.0f;
    horse.roll = 0.0f;
    horse.stride = 0.0f;

    int mounted = 0;
    float stamina = 100.0f;
    float dead_eye = 100.0f;
    int dead_eye_active = 0;
    int marked_count = 0;
    int volley_remaining = 0;
    float volley_timer = 0.0f;
    int prev_want_shoot = 0;

    float fire_cooldown = 0.0f;
    float recoil_kick = 0.0f;
    float round_reset_timer = 0.0f;
    float ragdoll_recover_timer = 0.0f;

    float cover_peek_x = 0.0f, cover_peek_z = 0.0f;
    float dpad_peek_x = 0.0f, dpad_peek_z = 0.0f;

    float stride_phase = 0.0f;
    int ragdoll_mode = 0;
    int grounded = 1;
    unsigned int prev_buttons = 0;

    float cam_yaw = 0.0f;
    float cam_pitch = 0.26f;
    float cam_dist = 7.8f;
    float cam_look_x = px, cam_look_y = py + 1.2f, cam_look_z = pz;

    float fog_r = 184.0f, fog_g = 164.0f, fog_b = 140.0f;
    float fog_near = 14.0f, fog_far = 48.0f;

    unsigned int prev_tick = sceKernelGetSystemTimeLow();

    while (g_running) {
        unsigned int now = sceKernelGetSystemTimeLow();
        float dt = (now - prev_tick) / 1000000.0f;
        prev_tick = now;
        if (dt <= 0.0f) dt = 1.0f / 60.0f;
        if (dt > 0.05f) dt = 0.05f;

        if (fire_cooldown > 0.0f) fire_cooldown -= dt;
        if (recoil_kick > 0.0f) recoil_kick = fmaxf(0.0f, recoil_kick - 6.5f * dt);

        SceCtrlData pad;
        sceCtrlReadBufferPositive(&pad, 1);

        float lx = (pad.Lx - 128) / 128.0f;
        float ly = (pad.Ly - 128) / 128.0f;
        if (fabsf(lx) < 0.15f) lx = 0.0f;
        if (fabsf(ly) < 0.15f) ly = 0.0f;

        unsigned int pressed = pad.Buttons & ~prev_buttons;
        prev_buttons = pad.Buttons;

        int aiming = (pad.Buttons & PSP_CTRL_LTRIGGER) != 0;
        int want_shoot = aiming && ((pad.Buttons & PSP_CTRL_RTRIGGER) != 0);
        int shoot_just_pressed = want_shoot && !prev_want_shoot;
        int shoot_just_released = !want_shoot && prev_want_shoot;
        prev_want_shoot = want_shoot;

        int dpad_left  = (pad.Buttons & PSP_CTRL_LEFT) != 0;
        int dpad_right = (pad.Buttons & PSP_CTRL_RIGHT) != 0;
        int dpad_up    = (pad.Buttons & PSP_CTRL_UP) != 0;
        int dpad_down  = (pad.Buttons & PSP_CTRL_DOWN) != 0;
        int any_dpad = dpad_left || dpad_right || dpad_up || dpad_down;

        if (aiming && (pressed & PSP_CTRL_CIRCLE) && !ragdoll_mode) {
            if (dead_eye_active) {
                dead_eye_active = 0;
                if (marked_count > 0) {
                    volley_remaining = marked_count;
                    volley_timer = 0.02f;
                }
                marked_count = 0;
            } else if (dead_eye > 8.0f) {
                dead_eye_active = 1;
                clear_marks();
                marked_count = 0;
                volley_remaining = 0;
            }
        }

        if (dead_eye_active && (!aiming || dead_eye <= 0.5f || ragdoll_mode)) {
            dead_eye_active = 0;
            if (marked_count > 0) {
                volley_remaining = marked_count;
                volley_timer = 0.02f;
            }
            marked_count = 0;
        }

        if (dead_eye_active) {
            dead_eye = clampf(dead_eye - 14.0f * dt, 0.0f, 100.0f);
        } else {
            dead_eye = clampf(dead_eye + 9.0f * dt, 0.0f, 100.0f);
        }

        float world_dt = dead_eye_active ? (dt * 0.28f) : dt;

        int near_cover = -1;
        if (!mounted && !ragdoll_mode && grounded) {
            float best_cd = 1.45f;
            for (int i = 0; i < PROP_COUNT; i++) {
                if (!g_props[i].is_cover) continue;
                float dx = g_props[i].x - px;
                float dz = g_props[i].z - pz;
                float dist = sqrtf(dx * dx + dz * dz);
                float edge_dist = dist - g_props[i].radius;
                if (edge_dist < best_cd && py <= g_props[i].y + g_props[i].sy + 0.35f) {
                    best_cd = edge_dist;
                    near_cover = i;
                }
            }
        }

        int in_cover = (near_cover >= 0);
        int peeking_shot = in_cover && (aiming || want_shoot || (volley_remaining > 0));

        if (in_cover && peeking_shot && !g_props[near_cover].is_wall) {
            float rx = -cosf(cam_yaw);
            float rz =  sinf(cam_yaw);
            float fx =  sinf(cam_yaw);
            float fz =  cosf(cam_yaw);
            float dx_in = 0.0f, dz_in = 0.0f;
            if (dpad_left)  { dx_in -= rx; dz_in -= rz; }
            if (dpad_right) { dx_in += rx; dz_in += rz; }
            if (dpad_up)    { dx_in += fx; dz_in += fz; }
            if (dpad_down)  { dx_in -= fx; dz_in -= fz; }
            float dlen = sqrtf(dx_in * dx_in + dz_in * dz_in);
            if (dlen > 0.01f) {
                dpad_peek_x = (dx_in / dlen) * 0.55f;
                dpad_peek_z = (dz_in / dlen) * 0.55f;
            }
        } else if (!in_cover) {
            dpad_peek_x = lerpf(dpad_peek_x, 0.0f, clampf(10.0f * dt, 0.0f, 1.0f));
            dpad_peek_z = lerpf(dpad_peek_z, 0.0f, clampf(10.0f * dt, 0.0f, 1.0f));
        }

        int manual_turn = dpad_left || dpad_right;
        float aim_turn_speed = aiming ? 1.65f : 2.15f;
        if (dpad_left)  cam_yaw = wrap_angle(cam_yaw - aim_turn_speed * dt);
        if (dpad_right) cam_yaw = wrap_angle(cam_yaw + aim_turn_speed * dt);

        if (dpad_up)   cam_pitch = clampf(cam_pitch - 1.05f * dt, 0.08f, 0.56f);
        if (dpad_down) cam_pitch = clampf(cam_pitch + 1.05f * dt, 0.08f, 0.56f);

        if (mounted && !any_dpad && !aiming && fabsf(horse.speed) > 7.5f) {
            float h_diff = wrap_angle(horse.yaw - cam_yaw);
            cam_yaw = wrap_angle(cam_yaw + h_diff * clampf(1.6f * dt, 0.0f, 1.0f));
        }

        int assisted_target = -1;
        if (aiming) {
            float best_score = 0.52f;
            for (int i = 0; i < TARGET_COUNT; i++) {
                if (g_targets[i].knocked) continue;
                float dx = g_targets[i].x - px;
                float dz = g_targets[i].z - pz;
                float d2 = dx * dx + dz * dz;
                if (d2 < 0.04f || d2 > 34.0f * 34.0f) continue;

                float to_target_yaw = atan2f(dx, dz);
                float ang_diff = fabsf(wrap_angle(to_target_yaw - cam_yaw));
                if (ang_diff < best_score) {
                    best_score = ang_diff;
                    assisted_target = i;
                }
            }

            if (assisted_target >= 0 && !manual_turn) {
                float dx = g_targets[assisted_target].x - px;
                float dz = g_targets[assisted_target].z - pz;
                float desired_yaw = atan2f(dx, dz);
                float diff = wrap_angle(desired_yaw - cam_yaw);
                float assist_rate = dead_eye_active ? 6.5f : 3.2f;
                cam_yaw = wrap_angle(cam_yaw + diff * clampf(assist_rate * dt, 0.0f, 1.0f));
            }

            if (!mounted && !ragdoll_mode) {
                yaw = cam_yaw;
            }
        }

        int sprinting = (!aiming) && ((pad.Buttons & PSP_CTRL_RTRIGGER) != 0) && (stamina > 2.0f) && !in_cover;

        if (sprinting) {
            stamina = clampf(stamina - 24.0f * world_dt, 0.0f, 100.0f);
        } else {
            stamina = clampf(stamina + 16.0f * world_dt, 0.0f, 100.0f);
        }

        if (dead_eye_active && shoot_just_pressed && !ragdoll_mode) {
            if (assisted_target >= 0 && !g_targets[assisted_target].knocked &&
                !g_targets[assisted_target].marked && marked_count < MAX_MARKS) {
                g_targets[assisted_target].marked = 1;
                marked_count++;
                recoil_kick = 0.14f;
            } else {
                float mx = px + cover_peek_x + sinf(cam_yaw) * 0.75f;
                float my = py + (peeking_shot ? 1.12f : 0.96f);
                float mz = pz + cover_peek_z + cosf(cam_yaw) * 0.75f;
                spawn_bullet(mx, my, mz, sinf(cam_yaw), -sinf(cam_pitch) * 0.65f + 0.03f, cosf(cam_yaw), 54.0f);
                recoil_kick = 0.24f;
            }
        }

        if (shoot_just_released && marked_count > 0) {
            volley_remaining = marked_count;
            volley_timer = 0.02f;
            dead_eye_active = 0;
            marked_count = 0;
        }

        if (volley_remaining > 0 && !ragdoll_mode) {
            volley_timer -= dt;
            if (volley_timer <= 0.0f) {
                int chosen = -1;
                for (int t = 0; t < TARGET_COUNT; t++) {
                    if (g_targets[t].marked && !g_targets[t].knocked) {
                        chosen = t;
                        break;
                    }
                }
                if (chosen >= 0) {
                    float mx = px + cover_peek_x + sinf(cam_yaw) * 0.75f;
                    float my = py + (peeking_shot ? 1.12f : 0.96f);
                    float mz = pz + cover_peek_z + cosf(cam_yaw) * 0.75f;
                    float dx = g_targets[chosen].x - mx;
                    float dy = (g_targets[chosen].y + 0.85f) - my;
                    float dz = g_targets[chosen].z - mz;
                    cam_yaw = wrap_angle(atan2f(dx, dz));
                    if (!mounted) yaw = cam_yaw;
                    spawn_bullet(mx, my, mz, dx, dy, dz, 62.0f);
                    g_targets[chosen].marked = 0;
                    recoil_kick = 0.30f;
                }
                volley_remaining--;
                volley_timer = 0.11f;
                if (volley_remaining <= 0) {
                    clear_marks();
                }
            }
        }

        if (!dead_eye_active && volley_remaining == 0 && want_shoot && fire_cooldown <= 0.0f && !ragdoll_mode) {
            float muzzle_x = px + cover_peek_x + sinf(cam_yaw) * 0.75f;
            float muzzle_y = py + (peeking_shot ? 1.12f : 0.96f);
            float muzzle_z = pz + cover_peek_z + cosf(cam_yaw) * 0.75f;

            float dir_x = sinf(cam_yaw);
            float dir_y = -sinf(cam_pitch) * 0.65f + 0.03f;
            float dir_z = cosf(cam_yaw);

            if (assisted_target >= 0) {
                float tx = g_targets[assisted_target].x;
                float ty = g_targets[assisted_target].y + 0.85f;
                float tz = g_targets[assisted_target].z;
                float to_yaw = atan2f(tx - muzzle_x, tz - muzzle_z);
                float yaw_err = fabsf(wrap_angle(to_yaw - cam_yaw));
                if (yaw_err < 0.14f) {
                    dir_x = tx - muzzle_x;
                    dir_y = ty - muzzle_y;
                    dir_z = tz - muzzle_z;
                }
            }

            spawn_bullet(muzzle_x, muzzle_y, muzzle_z, dir_x, dir_y, dir_z, 44.0f);
            fire_cooldown = 0.28f;
            recoil_kick = 0.35f;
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
                vx = horse.vx * 0.45f;
                vz = horse.vz * 0.45f;
                vy = 1.8f;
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

        if (pressed & PSP_CTRL_TRIANGLE) {
            mounted = 0;
            ragdoll_mode = 0;
            dead_eye_active = 0;
            marked_count = 0;
            volley_remaining = 0;
            clear_marks();
            ragdoll_recover_timer = 0.0f;
            stamina = 100.0f;
            dead_eye = 100.0f;
            round_reset_timer = 0.0f;
            px = 0.0f;
            pz = 0.0f;
            py = terrain_height(px, pz);
            vx = vy = vz = 0.0f;
            pitch = roll = spin_x = spin_z = 0.0f;
            horse.x = 4.5f;
            horse.z = 2.0f;
            horse.y = terrain_height(horse.x, horse.z);
            horse.vx = horse.vy = horse.vz = horse.speed = 0.0f;
            horse.push_time = 0.0f;
            horse.braking = 0.0f;
            horse.yaw = 0.4f;
            horse.pitch = horse.roll = 0.0f;
            cam_pitch = 0.26f;
            grounded = 1;
            init_targets(g_round_num);
        }

        if (mounted) {
            float stick_fwd = -ly;
            int rein_back = (stick_fwd < -0.05f);
            int deep_back = (stick_fwd < -0.60f);
            float turn_input = -lx;
            float base_turn = lerpf(2.2f, 1.35f, clampf(fabsf(horse.speed) / 16.0f, 0.0f, 1.0f));
            float pivot_boost = (rein_back && fabsf(horse.speed) < 1.3f && fabsf(turn_input) > 0.05f) ? 1.55f : 1.0f;
            horse.yaw = wrap_angle(horse.yaw + turn_input * base_turn * pivot_boost * world_dt);

            if (stick_fwd > 0.05f) {
                horse.braking = lerpf(horse.braking, 0.0f, clampf(10.0f * world_dt, 0.0f, 1.0f));
                horse.push_time += world_dt;
                float warmup = clampf(horse.push_time / 1.35f, 0.22f, 1.0f);
                float base_cap = sprinting ? 16.5f : 10.2f;
                float target_spd = stick_fwd * base_cap * warmup;
                float accel_rate = sprinting ? 4.4f : 2.6f;
                horse.speed = lerpf(horse.speed, target_spd, clampf(accel_rate * world_dt, 0.0f, 1.0f));
            } else if (rein_back) {
                horse.braking = lerpf(horse.braking, 1.0f, clampf(9.0f * world_dt, 0.0f, 1.0f));
                horse.push_time = fmaxf(0.0f, horse.push_time - 3.5f * world_dt);
                if (horse.speed > 0.15f) {
                    horse.speed = fmaxf(0.0f, horse.speed - 11.0f * (-stick_fwd) * world_dt);
                } else if (deep_back && fabsf(turn_input) < 0.05f) {
                    horse.speed = lerpf(horse.speed, -2.5f, clampf(4.5f * world_dt, 0.0f, 1.0f));
                } else {
                    horse.speed = lerpf(horse.speed, 0.0f, clampf(6.0f * world_dt, 0.0f, 1.0f));
                    if (fabsf(horse.speed) < 0.05f) horse.speed = 0.0f;
                }
            } else {
                horse.braking = lerpf(horse.braking, 0.0f, clampf(7.0f * world_dt, 0.0f, 1.0f));
                horse.push_time = fmaxf(0.0f, horse.push_time - 2.0f * world_dt);
                horse.speed = lerpf(horse.speed, 0.0f, clampf(3.2f * world_dt, 0.0f, 1.0f));
                if (fabsf(horse.speed) < 0.05f) horse.speed = 0.0f;
            }

            float hfx = sinf(horse.yaw);
            float hfz = cosf(horse.yaw);
            horse.vx = hfx * horse.speed;
            horse.vz = hfz * horse.speed;

            horse.x = clampf(horse.x + horse.vx * world_dt, -bound, bound);
            horse.z = clampf(horse.z + horse.vz * world_dt, -bound, bound);
            horse.y = terrain_height(horse.x, horse.z);

            float h_front = terrain_height(horse.x + hfx * 0.8f, horse.z + hfz * 0.8f);
            float h_back  = terrain_height(horse.x - hfx * 0.8f, horse.z - hfz * 0.8f);
            float slope_pitch = clampf(atan2f(h_front - h_back, 1.6f), -0.35f, 0.35f);
            float brake_pitch = -horse.braking * clampf(horse.speed / 12.0f, 0.0f, 1.0f) * 0.14f;
            horse.pitch = lerpf(horse.pitch, slope_pitch + clampf(horse.speed / 30.0f, -0.06f, 0.14f) + brake_pitch,
                                clampf(8.5f * world_dt, 0.0f, 1.0f));
            horse.roll  = lerpf(horse.roll, -turn_input * clampf(fabsf(horse.speed) / 11.0f + (rein_back ? 0.35f : 0.0f), 0.0f, 1.0f) * 0.16f,
                                clampf(8.5f * world_dt, 0.0f, 1.0f));

            if (fabsf(horse.speed) > 0.20f) {
                horse.stride += (1.8f + fabsf(horse.speed) * (sprinting ? 1.45f : 1.05f)) * world_dt;
            } else if (rein_back && fabsf(turn_input) > 0.05f) {
                horse.stride += 3.2f * world_dt;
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
                    horse.speed *= -0.25f;
                    horse.push_time = 0.0f;
                    if (impact_spd > 8.5f) {
                        mounted = 0;
                        ragdoll_mode = 1;
                        ragdoll_recover_timer = 1.35f;
                        px = horse.x;
                        py = horse.y + 1.2f;
                        pz = horse.z;
                        vx = nx * (impact_spd * 0.75f);
                        vz = nz * (impact_spd * 0.75f);
                        vy = 5.0f;
                        spin_x = 8.5f;
                        spin_z = -6.5f;
                        break;
                    }
                }
            }

            if (mounted) {
                px = horse.x;
                py = horse.y + 1.18f + fabsf(sinf(horse.stride)) * 0.08f;
                pz = horse.z;
                vx = horse.vx;
                vz = horse.vz;
                yaw = horse.yaw;
                pitch = horse.pitch;
                roll = horse.roll;
                cover_peek_x = 0.0f;
                cover_peek_z = 0.0f;
            }
        } else {
            horse.braking = lerpf(horse.braking, 0.0f, clampf(8.0f * world_dt, 0.0f, 1.0f));
            horse.y = terrain_height(horse.x, horse.z);
            horse.pitch = lerpf(horse.pitch, 0.0f, clampf(8.0f * world_dt, 0.0f, 1.0f));
            horse.roll  = lerpf(horse.roll, 0.0f, clampf(8.0f * world_dt, 0.0f, 1.0f));
            if (fabsf(horse.speed) > 0.05f) {
                horse.speed *= powf(0.15f, world_dt);
                horse.x = clampf(horse.x + sinf(horse.yaw) * horse.speed * world_dt, -bound, bound);
                horse.z = clampf(horse.z + cosf(horse.yaw) * horse.speed * world_dt, -bound, bound);
                horse.y = terrain_height(horse.x, horse.z);
                horse.stride += fabsf(horse.speed) * 1.15f * world_dt;
            } else {
                horse.speed = 0.0f;
                horse.push_time = 0.0f;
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

                float speed = sprinting ? 10.5f : (in_cover ? 3.4f : 6.2f);
                vx = lerpf(vx, wish_x * speed, clampf(8.5f * world_dt, 0.0f, 1.0f));
                vz = lerpf(vz, wish_z * speed, clampf(8.5f * world_dt, 0.0f, 1.0f));

                if (!aiming && len > 0.05f) {
                    yaw = atan2f(wish_x, wish_z);
                }

                if ((pressed & PSP_CTRL_CROSS) && grounded && !in_cover) {
                    vy = 6.8f;
                    grounded = 0;
                }

                float pre_vy = vy;
                vy -= 18.5f * world_dt;
                px += vx * world_dt;
                py += vy * world_dt;
                pz += vz * world_dt;

                float ground_y = terrain_height(px, pz);
                if (py <= ground_y) {
                    py = ground_y;
                    if (!grounded && pre_vy < -12.5f) {
                        ragdoll_mode = 1;
                        ragdoll_recover_timer = 1.25f;
                        vy = -pre_vy * 0.32f;
                        spin_x = 7.5f;
                        spin_z = -5.5f;
                    } else {
                        vy = 0.0f;
                    }
                    grounded = 1;
                }

                if (grounded && horiz_speed > 0.4f) {
                    stride_phase += horiz_speed * 1.45f * world_dt;
                } else {
                    stride_phase = lerpf(stride_phase, 0.0f, clampf(10.0f * world_dt, 0.0f, 1.0f));
                }

                int low_cover = in_cover && (g_props[near_cover].sy < 1.8f);
                float crouch_pitch = (in_cover && !peeking_shot) ? (low_cover ? 0.28f : 0.42f) : 0.0f;
                float lean = clampf(horiz_speed / 11.0f, 0.0f, 1.0f) * (sprinting ? 0.22f : 0.10f) + crouch_pitch;
                pitch = lerpf(pitch, lean, clampf(12.0f * world_dt, 0.0f, 1.0f));
                roll = lerpf(roll, 0.0f, clampf(12.0f * world_dt, 0.0f, 1.0f));

                float tgt_peek_x = 0.0f;
                float tgt_peek_z = 0.0f;
                if (peeking_shot && near_cover >= 0) {
                    if (g_props[near_cover].is_wall) {
                        float tx = (g_props[near_cover].sx >= g_props[near_cover].sz) ? 1.0f : 0.0f;
                        float tz = (g_props[near_cover].sx >= g_props[near_cover].sz) ? 0.0f : 1.0f;
                        float aim_dot = sinf(cam_yaw) * tx + cosf(cam_yaw) * tz;
                        float sign = (aim_dot >= 0.0f) ? 1.0f : -1.0f;
                        tgt_peek_x = tx * sign * 0.55f;
                        tgt_peek_z = tz * sign * 0.55f;
                    } else {
                        if (fabsf(dpad_peek_x) > 0.02f || fabsf(dpad_peek_z) > 0.02f) {
                            tgt_peek_x = dpad_peek_x;
                            tgt_peek_z = dpad_peek_z;
                        } else {
                            float side_x = -cosf(cam_yaw) * 0.42f;
                            float side_z =  sinf(cam_yaw) * 0.42f;
                            tgt_peek_x = sinf(cam_yaw) * 0.28f + side_x;
                            tgt_peek_z = cosf(cam_yaw) * 0.28f + side_z;
                        }
                    }
                }
                cover_peek_x = lerpf(cover_peek_x, tgt_peek_x, clampf(12.0f * world_dt, 0.0f, 1.0f));
                cover_peek_z = lerpf(cover_peek_z, tgt_peek_z, clampf(12.0f * world_dt, 0.0f, 1.0f));
            } else {
                cover_peek_x = 0.0f;
                cover_peek_z = 0.0f;
                float pre_vy = vy;
                vy -= 18.5f * world_dt;
                px += vx * world_dt;
                py += vy * world_dt;
                pz += vz * world_dt;

                pitch += spin_x * world_dt;
                roll += spin_z * world_dt;

                float ground_y = terrain_height(px, pz);
                if (py <= ground_y) {
                    py = ground_y;
                    if (fabsf(vy) > 1.5f) {
                        float hard_fall = (fabsf(pre_vy) > 9.5f) ? 1.25f : 1.0f;
                        vy = -vy * 0.36f * hard_fall;
                        vx *= 0.72f;
                        vz *= 0.72f;
                        spin_x *= 0.70f * hard_fall;
                        spin_z *= 0.70f * hard_fall;
                    } else {
                        vy = 0.0f;
                        vx *= powf(0.14f, world_dt);
                        vz *= powf(0.14f, world_dt);
                        spin_x *= powf(0.10f, world_dt);
                        spin_z *= powf(0.10f, world_dt);
                    }
                }

                if (ragdoll_recover_timer > 0.0f) {
                    ragdoll_recover_timer -= world_dt;
                }
                if (ragdoll_recover_timer <= 0.0f && sqrtf(vx * vx + vz * vz) < 1.2f && py <= ground_y + 0.05f) {
                    ragdoll_mode = 0;
                    pitch = 0.0f;
                    roll = 0.0f;
                    spin_x = spin_z = 0.0f;
                    grounded = 1;
                }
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
                        vx = nx * 5.5f;
                        vz = nz * 5.5f;
                        vy = fmaxf(vy, 3.5f);
                        spin_x += 4.5f;
                        spin_z -= 4.5f;
                    }
                }
            }

            px = clampf(px, -bound, bound);
            pz = clampf(pz, -bound, bound);
        }

        for (int i = 0; i < BULLET_COUNT; i++) {
            if (!g_bullets[i].active) continue;
            g_bullets[i].prev_x = g_bullets[i].x;
            g_bullets[i].prev_y = g_bullets[i].y;
            g_bullets[i].prev_z = g_bullets[i].z;

            g_bullets[i].vy -= 9.8f * world_dt;
            g_bullets[i].x += g_bullets[i].vx * world_dt;
            g_bullets[i].y += g_bullets[i].vy * world_dt;
            g_bullets[i].z += g_bullets[i].vz * world_dt;
            g_bullets[i].life -= world_dt;

            float gy = terrain_height(g_bullets[i].x, g_bullets[i].z);
            if (g_bullets[i].y <= gy || g_bullets[i].life <= 0.0f ||
                fabsf(g_bullets[i].x) > bound || fabsf(g_bullets[i].z) > bound) {
                g_bullets[i].active = 0;
                continue;
            }

            int blocked_by_cover = 0;
            if (!peeking_shot) {
                for (int p = 0; p < PROP_COUNT; p++) {
                    if (!g_props[p].is_cover) continue;
                    float pdx = g_bullets[i].x - g_props[p].x;
                    float pdz = g_bullets[i].z - g_props[p].z;
                    if ((pdx * pdx + pdz * pdz) <= (g_props[p].radius * g_props[p].radius) &&
                        g_bullets[i].y >= g_props[p].y &&
                        g_bullets[i].y <= g_props[p].y + g_props[p].sy) {
                        blocked_by_cover = 1;
                        break;
                    }
                }
            }
            if (blocked_by_cover) {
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
                    g_targets[t].marked = 0;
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
                g_targets[t].hit_flash -= world_dt;
            }
            if (g_targets[t].knocked) {
                knocked_count++;
                g_targets[t].vy -= 18.0f * world_dt;
                g_targets[t].x = clampf(g_targets[t].x + g_targets[t].vx * world_dt, -bound, bound);
                g_targets[t].z = clampf(g_targets[t].z + g_targets[t].vz * world_dt, -bound, bound);
                g_targets[t].y += g_targets[t].vy * world_dt;
                g_targets[t].pitch += g_targets[t].spin_x * world_dt;
                g_targets[t].roll += g_targets[t].spin_z * world_dt;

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
                        g_targets[t].vx *= powf(0.15f, world_dt);
                        g_targets[t].vz *= powf(0.15f, world_dt);
                        g_targets[t].spin_x *= powf(0.12f, world_dt);
                        g_targets[t].spin_z *= powf(0.12f, world_dt);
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
                marked_count = 0;
                volley_remaining = 0;
                g_round_num++;
                init_targets(g_round_num);
            }
        } else {
            round_reset_timer = 0.0f;
        }

        float mesa_mood = clampf(((px - 6.0f) - (pz + 3.0f)) * 0.06f, 0.0f, 1.0f);
        float hollow_mood = clampf(((-px - 6.0f) + (pz - 3.0f)) * 0.06f, 0.0f, 1.0f);
        float town_mood = town_flatten_factor(px, pz);
        float elev_t = clampf((py + 4.0f) / 10.0f, 0.0f, 1.0f);

        float base_fog_r = lerpf(184.0f, 206.0f, elev_t);
        float base_fog_g = lerpf(164.0f, 146.0f, elev_t);
        float base_fog_b = lerpf(140.0f, 112.0f, elev_t);

        base_fog_r = lerpf(base_fog_r, 214.0f, mesa_mood * 0.35f);
        base_fog_g = lerpf(base_fog_g, 148.0f, mesa_mood * 0.35f);
        base_fog_b = lerpf(base_fog_b, 104.0f, mesa_mood * 0.35f);

        base_fog_r = lerpf(base_fog_r, 128.0f, hollow_mood * 0.35f);
        base_fog_g = lerpf(base_fog_g, 134.0f, hollow_mood * 0.35f);
        base_fog_b = lerpf(base_fog_b, 142.0f, hollow_mood * 0.35f);

        base_fog_r = lerpf(base_fog_r, 204.0f, town_mood * 0.25f);
        base_fog_g = lerpf(base_fog_g, 168.0f, town_mood * 0.25f);
        base_fog_b = lerpf(base_fog_b, 128.0f, town_mood * 0.25f);

        float tgt_r = dead_eye_active ? 196.0f : (aiming ? 158.0f : base_fog_r);
        float tgt_g = dead_eye_active ? 142.0f : (aiming ? 143.0f : base_fog_g);
        float tgt_b = dead_eye_active ?  86.0f : (aiming ? 117.0f : base_fog_b);
        float tgt_near = dead_eye_active ? 10.5f : (aiming ? 12.0f : lerpf(14.0f, 16.0f, elev_t));
        float tgt_far  = dead_eye_active ? 36.0f : (aiming ? 40.0f : lerpf(48.0f, 54.0f, elev_t));

        float fog_smooth = clampf(4.5f * dt, 0.0f, 1.0f);
        fog_r = lerpf(fog_r, tgt_r, fog_smooth);
        fog_g = lerpf(fog_g, tgt_g, fog_smooth);
        fog_b = lerpf(fog_b, tgt_b, fog_smooth);
        fog_near = lerpf(fog_near, tgt_near, fog_smooth);
        fog_far = lerpf(fog_far, tgt_far, fog_smooth);
        unsigned int sky_col = make_abgr(fog_r, fog_g, fog_b);

        float dist_target = (dead_eye_active ? 5.2f : (aiming ? 6.0f : (mounted ? 9.2f : 7.6f))) + recoil_kick * 0.45f;
        cam_dist = lerpf(cam_dist, dist_target, clampf(7.5f * dt, 0.0f, 1.0f));

        float cam_smooth = clampf(7.5f * dt, 0.0f, 1.0f);
        cam_look_x = lerpf(cam_look_x, px + cover_peek_x * 0.5f, cam_smooth);
        cam_look_y = lerpf(cam_look_y, py + (ragdoll_mode ? 0.55f : (in_cover && !peeking_shot ? 0.90f : 1.25f)) + recoil_kick * 0.14f, cam_smooth);
        cam_look_z = lerpf(cam_look_z, pz + cover_peek_z * 0.5f, cam_smooth);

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
        sceGumPerspective(dead_eye_active ? 44.0f : (aiming ? 50.0f : 60.0f),
                          (float)SCR_WIDTH / (float)SCR_HEIGHT, 0.2f, 95.0f);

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
                                (g_targets[t].marked ? 0xFF3040FF :
                                (g_targets[t].knocked ? 0xFF5A4A42 : 0xFF3D5C8A));
            draw_box_entity(g_targets[t].x, g_targets[t].y + 0.2f, g_targets[t].z,
                            0.0f, g_targets[t].pitch, g_targets[t].roll,
                            0.72f, 1.35f, 0.45f, tcol);
        }

        for (int i = 0; i < BULLET_COUNT; i++) {
            if (g_bullets[i].active) {
                draw_bullet_tracer(&g_bullets[i]);
            }
        }

        draw_horse_mount(&horse);

        float spd_ratio = clampf(sqrtf(vx * vx + vz * vz) / 11.0f, 0.0f, 1.0f);
        draw_john_marston(px, py, pz,
                          yaw, pitch, roll,
                          stride_phase, spd_ratio,
                          mounted, aiming, dead_eye_active,
                          sprinting, in_cover, peeking_shot,
                          ragdoll_mode, vx, vy, vz,
                          cover_peek_x, cover_peek_z);

        sceGuFinish();
        sceGuSync(0, 0);

        sceDisplayWaitVblankStart();
        sceGuSwapBuffers();
    }

    sceGuTerm();
    sceKernelExitGame();
    return 0;
}
