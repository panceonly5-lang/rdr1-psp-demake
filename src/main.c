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

#define GRID_N 48
#define CELL_SIZE 1.2f
#define VERTEX_COUNT ((GRID_N) * (GRID_N) * 6)
#define ROCK_COUNT 8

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
} RockProp;

static unsigned int __attribute__((aligned(16))) g_list[262144];
static TerrainVertex __attribute__((aligned(16))) g_terrain[VERTEX_COUNT];
static RockProp g_rocks[ROCK_COUNT];

static int g_running = 1;

static int exit_callback(int arg1, int arg2, void *common) {
    g_running = 0;
    return 0;
}

static int callback_thread(SceSize args, void *argp) {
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

static float terrain_height(float x, float z) {
    float h1 = sinf(x * 0.14f) * cosf(z * 0.14f) * 2.6f;
    float h2 = sinf((x + z) * 0.06f) * 4.2f;
    float ridge = cosf(sqrtf(x * x + z * z) * 0.12f) * 1.4f;
    return h1 + h2 + ridge;
}

static unsigned int height_to_color(float h) {
    float t = clampf((h + 5.0f) / 11.0f, 0.0f, 1.0f);
    int r = (int)lerpf(118.0f, 198.0f, t);
    int g = (int)lerpf(82.0f,  156.0f, t);
    int b = (int)lerpf(56.0f,  112.0f, t);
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

            unsigned int c00 = height_to_color(y00);
            unsigned int c10 = height_to_color(y10);
            unsigned int c01 = height_to_color(y01);
            unsigned int c11 = height_to_color(y11);

            g_terrain[idx++] = (TerrainVertex){ c00, x0, y00, z0 };
            g_terrain[idx++] = (TerrainVertex){ c01, x0, y01, z1 };
            g_terrain[idx++] = (TerrainVertex){ c10, x1, y10, z0 };

            g_terrain[idx++] = (TerrainVertex){ c10, x1, y10, z0 };
            g_terrain[idx++] = (TerrainVertex){ c01, x0, y01, z1 };
            g_terrain[idx++] = (TerrainVertex){ c11, x1, y11, z1 };
        }
    }

    sceKernelDcacheWritebackInvalidateRange(g_terrain, sizeof(g_terrain));
}

static void init_rocks(void) {
    float coords[ROCK_COUNT][5] = {
        {  6.5f,  5.0f, 1.8f, 1.5f, 1.4f },
        { -8.0f,  7.5f, 2.4f, 2.0f, 2.2f },
        {  9.0f, -7.0f, 1.5f, 1.2f, 1.6f },
        { -6.0f, -9.5f, 2.1f, 2.6f, 1.8f },
        { 14.0f,  2.0f, 2.6f, 2.2f, 2.4f },
        {-13.5f, -2.5f, 1.7f, 1.4f, 1.5f },
        {  1.5f, 14.5f, 2.2f, 1.8f, 2.0f },
        { -2.0f,-14.0f, 1.9f, 1.6f, 1.7f }
    };

    for (int i = 0; i < ROCK_COUNT; i++) {
        float rx = coords[i][0];
        float rz = coords[i][1];
        float sx = coords[i][2];
        float sy = coords[i][3];
        float sz = coords[i][4];
        float gy = terrain_height(rx, rz);

        g_rocks[i].x = rx;
        g_rocks[i].y = gy - 0.25f;
        g_rocks[i].z = rz;
        g_rocks[i].sx = sx;
        g_rocks[i].sy = sy;
        g_rocks[i].sz = sz;
        g_rocks[i].radius = ((sx + sz) * 0.25f) + 0.35f;
        g_rocks[i].yaw = i * 0.75f;
        g_rocks[i].color = (i % 2 == 0) ? 0xFF5A524A : 0xFF6B6056;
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
    sceGuShadeModel(GU_SMOOTH);

    sceGuEnable(GU_FOG);
    sceGuFog(12.0f, 38.0f, 0xFF8CA4B8);

    sceGuFinish();
    sceGuSync(0, 0);

    sceDisplayWaitVblankStart();
    sceGuDisplay(GU_TRUE);
}

int main(void) {
    setup_callbacks();
    init_gu();
    build_terrain_mesh();
    init_rocks();

    sceCtrlSetSamplingCycle(0);
    sceCtrlSetSamplingMode(PSP_CTRL_MODE_ANALOG);

    float px = 0.0f;
    float py = terrain_height(0.0f, 0.0f);
    float pz = 0.0f;
    float vx = 0.0f, vy = 0.0f, vz = 0.0f;

    float yaw = 0.0f;
    float pitch = 0.0f, roll = 0.0f;
    float spin_x = 0.0f, spin_y = 0.0f, spin_z = 0.0f;

    int ragdoll_mode = 0;
    int grounded = 1;
    unsigned int prev_buttons = 0;

    float cam_yaw = 0.0f;
    float cam_pitch = 0.28f;
    float cam_dist = 7.5f;
    float cam_look_x = px, cam_look_y = py + 1.1f, cam_look_z = pz;

    unsigned int prev_tick = sceKernelGetSystemTimeLow();

    while (g_running) {
        unsigned int now = sceKernelGetSystemTimeLow();
        float dt = (now - prev_tick) / 1000000.0f;
        prev_tick = now;
        if (dt <= 0.0f) dt = 1.0f / 60.0f;
        if (dt > 0.05f) dt = 0.05f;

        SceCtrlData pad;
        sceCtrlReadBufferPositive(&pad, 1);

        float lx = (pad.Lx - 128) / 128.0f;
        float ly = (pad.Ly - 128) / 128.0f;
        if (fabsf(lx) < 0.15f) lx = 0.0f;
        if (fabsf(ly) < 0.15f) ly = 0.0f;

        if (pad.Buttons & PSP_CTRL_LEFT)  cam_yaw -= 2.0f * dt;
        if (pad.Buttons & PSP_CTRL_RIGHT) cam_yaw += 2.0f * dt;
        if (pad.Buttons & PSP_CTRL_UP)    cam_pitch = clampf(cam_pitch - 1.4f * dt, -0.25f, 0.85f);
        if (pad.Buttons & PSP_CTRL_DOWN)  cam_pitch = clampf(cam_pitch + 1.4f * dt, -0.25f, 0.85f);

        unsigned int pressed = pad.Buttons & ~prev_buttons;
        prev_buttons = pad.Buttons;

        if (pressed & PSP_CTRL_CIRCLE) {
            ragdoll_mode = !ragdoll_mode;
            if (ragdoll_mode) {
                float fwd_x = sinf(cam_yaw);
                float fwd_z = cosf(cam_yaw);
                vx += fwd_x * 6.5f;
                vz += fwd_z * 6.5f;
                vy += 4.5f;
                spin_x = 7.0f;
                spin_y = 4.2f;
                spin_z = -5.5f;
                grounded = 0;
            } else {
                pitch = 0.0f;
                roll = 0.0f;
                spin_x = spin_y = spin_z = 0.0f;
            }
        }

        if (pressed & PSP_CTRL_TRIANGLE) {
            px = 0.0f;
            pz = 0.0f;
            py = terrain_height(px, pz);
            vx = vy = vz = 0.0f;
            pitch = roll = spin_x = spin_y = spin_z = 0.0f;
            ragdoll_mode = 0;
            grounded = 1;
        }

        if (!ragdoll_mode) {
            /* Forward is +cam_yaw; screen-right is -cos(cam_yaw), +sin(cam_yaw) */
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

            float speed = 6.2f;
            vx = lerpf(vx, wish_x * speed, clampf(10.0f * dt, 0.0f, 1.0f));
            vz = lerpf(vz, wish_z * speed, clampf(10.0f * dt, 0.0f, 1.0f));

            if (len > 0.05f) {
                yaw = atan2f(wish_x, wish_z);
            }

            if ((pressed & PSP_CTRL_CROSS) && grounded) {
                vy = 6.8f;
                grounded = 0;
            }

            vy -= 18.0f * dt;
            px += vx * dt;
            py += vy * dt;
            pz += vz * dt;

            float ground_y = terrain_height(px, pz);
            if (py <= ground_y) {
                py = ground_y;
                vy = 0.0f;
                grounded = 1;
            }

            pitch = lerpf(pitch, 0.0f, clampf(12.0f * dt, 0.0f, 1.0f));
            roll = lerpf(roll, 0.0f, clampf(12.0f * dt, 0.0f, 1.0f));
        } else {
            vy -= 18.0f * dt;
            px += vx * dt;
            py += vy * dt;
            pz += vz * dt;

            pitch += spin_x * dt;
            yaw += spin_y * dt;
            roll += spin_z * dt;

            float ground_y = terrain_height(px, pz);
            if (py <= ground_y) {
                py = ground_y;
                if (fabsf(vy) > 1.5f) {
                    vy = -vy * 0.38f;
                    vx *= 0.72f;
                    vz *= 0.72f;
                    spin_x *= 0.70f;
                    spin_y *= 0.70f;
                    spin_z *= 0.70f;
                } else {
                    vy = 0.0f;
                    vx *= powf(0.12f, dt);
                    vz *= powf(0.12f, dt);
                    spin_x *= powf(0.08f, dt);
                    spin_y *= powf(0.08f, dt);
                    spin_z *= powf(0.08f, dt);
                }
            }
        }

        /* Simple rock circle collision + bounce impulse when tumbling */
        float body_r = 0.45f;
        for (int i = 0; i < ROCK_COUNT; i++) {
            float dx = px - g_rocks[i].x;
            float dz = pz - g_rocks[i].z;
            float dist = sqrtf(dx * dx + dz * dz);
            float min_dist = body_r + g_rocks[i].radius;
            if (dist < min_dist && py < g_rocks[i].y + g_rocks[i].sy) {
                float nx = (dist > 0.0001f) ? (dx / dist) : 1.0f;
                float nz = (dist > 0.0001f) ? (dz / dist) : 0.0f;
                px = g_rocks[i].x + nx * min_dist;
                pz = g_rocks[i].z + nz * min_dist;
                if (ragdoll_mode) {
                    vx = nx * 5.0f;
                    vz = nz * 5.0f;
                    vy = fmaxf(vy, 3.2f);
                    spin_x += 4.5f;
                    spin_z -= 4.5f;
                }
            }
        }

        float bound = (GRID_N * CELL_SIZE) * 0.45f;
        px = clampf(px, -bound, bound);
        pz = clampf(pz, -bound, bound);

        float cam_smooth = clampf(7.5f * dt, 0.0f, 1.0f);
        cam_look_x = lerpf(cam_look_x, px, cam_smooth);
        cam_look_y = lerpf(cam_look_y, py + (ragdoll_mode ? 0.55f : 1.2f), cam_smooth);
        cam_look_z = lerpf(cam_look_z, pz, cam_smooth);

        float horiz_dist = cosf(cam_pitch) * cam_dist;
        float eye_x = cam_look_x - sinf(cam_yaw) * horiz_dist;
        float eye_z = cam_look_z - cosf(cam_yaw) * horiz_dist;
        float eye_y = cam_look_y + sinf(cam_pitch) * cam_dist;

        /* Prevent camera eye from clipping beneath terrain slopes */
        float eye_ground = terrain_height(eye_x, eye_z) + 0.9f;
        if (eye_y < eye_ground) {
            eye_y = eye_ground;
        }

        sceGuStart(GU_DIRECT, g_list);
        sceGuClearColor(0xFF8CA4B8);
        sceGuClearDepth(0);
        sceGuClear(GU_COLOR_BUFFER_BIT | GU_DEPTH_BUFFER_BIT);

        sceGumMatrixMode(GU_PROJECTION);
        sceGumLoadIdentity();
        sceGumPerspective(60.0f, (float)SCR_WIDTH / (float)SCR_HEIGHT, 0.2f, 80.0f);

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

        for (int i = 0; i < ROCK_COUNT; i++) {
            draw_box_entity(g_rocks[i].x, g_rocks[i].y, g_rocks[i].z,
                            g_rocks[i].yaw, 0.0f, 0.0f,
                            g_rocks[i].sx, g_rocks[i].sy, g_rocks[i].sz,
                            g_rocks[i].color);
        }

        unsigned int body_col = ragdoll_mode ? 0xFF3A48C8 : 0xFF2B2A29;
        draw_box_entity(px, py, pz, yaw, pitch, roll, 0.65f, 1.35f, 0.45f, body_col);
        draw_box_entity(px + sinf(yaw) * 0.35f, py + 0.75f, pz + cosf(yaw) * 0.35f,
                        yaw, pitch, roll, 0.22f, 0.22f, 0.35f, 0xFFE0B070);

        sceGuFinish();
        sceGuSync(0, 0);

        sceDisplayWaitVblankStart();
        sceGuSwapBuffers();
    }

    sceGuTerm();
    sceKernelExitGame();
    return 0;
}
