/*
 * BLOODLINE  -  a 2D top-down stealth slasher for Nintendo 3DS / 2DS
 * ------------------------------------------------------------------
 * Mix of POSTAL (dark humour, brutal melee, guns) and MANHUNT
 * (stealth, executions from behind, noise, hide in the shadows).
 *
 * TOP SCREEN    (400x240): the game world, vision cones, gore.
 * BOTTOM SCREEN (320x240): tactical radar (touch to throw a bottle),
 *                          weapon buttons, status.
 *
 * Needs: devkitARM + libctru + citro2d + citro3d (devkitPro).
 * No external assets - everything is drawn with primitives.
 */

#include <3ds.h>
#include <citro2d.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <math.h>

/* ------------------------------------------------------------------ */
/* constants                                                           */
/* ------------------------------------------------------------------ */
#define TOP_W 400
#define TOP_H 240
#define TILE 16
#define MAPW 60
#define MAPH 40
#define MAX_EN 24
#define MAX_PICK 48
#define MAX_PART 380
#define MAX_DECAL 1000
#define MAX_PROJ 48
#define MAX_RING 10
#define PATHMAX 160
#define Z 0.5f
#define DT (1.0f / 60.0f)
#define PI 3.14159265f
#define FOV 1.25f /* ~72 degrees */

#define RGBA(r, g, b, a) C2D_Color32((r), (g), (b), (a))

enum { T_FLOOR = 0, T_WALL, T_CRATE, T_DARK, T_EXIT };
enum { S_PATROL = 0, S_SUSPECT, S_INVEST, S_SEARCH, S_CHASE, S_DEAD };
enum { ST_TITLE = 0, ST_PLAY, ST_PAUSE, ST_DEAD, ST_WIN };
enum { P_BOTTLE = 0, P_MED, P_AMMO, P_BAT };

/* ------------------------------------------------------------------ */
/* data types                                                          */
/* ------------------------------------------------------------------ */
typedef struct {
    float x, y, face, hp;
    int weapon, has[4], ammo, bottles, medkits;
    float atkT, swing, execT, hurtT, charge, stepT, bottleCD;
    int sneak, sprint, moving;
    const char *execName;
    float touchX, touchY, touchT;
} Player;

typedef struct {
    int active, type, state;
    float x, y, face, hp;
    float aware, timer, t, wait, losT, lastSeenT, atkT, aimT, hitFlash, deathT;
    float spurt, spurtAng, alertIcon, repathT, spin;
    float gx, gy, lastX, lastY, hx, hy, wx, wy;
    int goingB, seen, vis, found, repathCount, pathLen, pathIdx, mutil;
    int path[PATHMAX];
} Enemy;

typedef struct { int active, type; float x, y, t; } Pickup;
typedef struct { float x, y, vx, vy, life, sz; u32 col; int kind; } Part;
typedef struct { float x, y; unsigned char w, h, c; } Decal;
typedef struct {
    int active, kind;
    float x, y, sx, sy, tx, ty, t, dur, vx, vy, life, rot;
} Proj;
typedef struct { float x, y, r, maxr, t; int active; } Ring;

/* ------------------------------------------------------------------ */
/* globals                                                             */
/* ------------------------------------------------------------------ */
static unsigned char tiles[MAPH][MAPW];
static unsigned char reach[MAPH][MAPW];
static int reachReady = 0;
static int roomSeen[6];
static int roomDark[6];
static Player P;
static Enemy en[MAX_EN];
static Pickup pk[MAX_PICK];
static Part parts[MAX_PART];
static Decal decals[MAX_DECAL];
static int decalIdx = 0, decalCount = 0;
static Proj prj[MAX_PROJ];
static Ring rings[MAX_RING];

static int gstate = ST_TITLE;
static int level = 1, score = 0, kills = 0, stealthKills = 0, alerts = 0;
static int totalGuards = 0;
static float levelTime = 0, shake = 0, tracerT = 0, flashT = 0, execMax = 0.9f;
static float tracerX0, tracerY0, tracerX1, tracerY1;
static float camX = 0, camY = 0;
static float globalT = 0;
static char msg[96];
static float msgT = 0;
static int bestScore = 0;
static int anyChase = 0, anySeen = 0;
static int winBonus = 0;

static C2D_TextBuf g_buf;
static u32 rngState = 1;

static const char *WNAME[4] = {"FISTS", "KNIFE", "BAT", "PISTOL"};
static const float W_DMG[4] = {14, 26, 48, 55};
static const float W_RANGE[4] = {22, 25, 30, 0};
static const float W_CD[4] = {0.32f, 0.26f, 0.55f, 0.45f};
static const float W_NOISE[4] = {38, 24, 100, 330};
static const char *EXEC_NAME[3] = {"NECK SNAP", "THROAT SLIT", "SKULL CRUSH"};
static const char *LEVEL_NAME[6] = {"PARADISE TRAILER PARK", "THE SLAUGHTERHOUSE", "DEAD MALL",
                                    "POST OFFICE (GOING POSTAL)", "CHEMICAL PLANT", "THE LAST DEAD END"};

/* ------------------------------------------------------------------ */
/* utils                                                               */
/* ------------------------------------------------------------------ */
static u32 rnd(void) { rngState = rngState * 1664525u + 1013904223u; return rngState >> 8; }
static float frand(void) { return (rnd() & 0xFFFF) / 65535.0f; }
static int irand(int n) { return n > 0 ? (int)(rnd() % (u32)n) : 0; }
static float frange(float a, float b) { return a + (b - a) * frand(); }
static float clampf(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }
static float angDiff(float a, float b) {
    float d = b - a;
    while (d > PI) d -= 2 * PI;
    while (d < -PI) d += 2 * PI;
    return d;
}
static void turnTo(float *a, float target, float rate) {
    float d = angDiff(*a, target);
    if (d > rate) d = rate;
    if (d < -rate) d = -rate;
    *a += d;
}
static float dist2(float x0, float y0, float x1, float y1) {
    float dx = x1 - x0, dy = y1 - y0;
    return sqrtf(dx * dx + dy * dy);
}
static void setMsg(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    msgT = 2.6f;
}

/* ------------------------------------------------------------------ */
/* map helpers                                                         */
/* ------------------------------------------------------------------ */
static int tileAt(int tx, int ty) {
    if (tx < 0 || ty < 0 || tx >= MAPW || ty >= MAPH) return T_WALL;
    return tiles[ty][tx];
}
static int solidTile(int t) { return t == T_WALL || t == T_CRATE; }
static int solidAtPx(float x, float y) { return solidTile(tileAt((int)floorf(x / TILE), (int)floorf(y / TILE))); }
static int sightBlockAt(float x, float y) { return tileAt((int)floorf(x / TILE), (int)floorf(y / TILE)) == T_WALL; }
static int los(float x0, float y0, float x1, float y1) {
    float dx = x1 - x0, dy = y1 - y0;
    float d = sqrtf(dx * dx + dy * dy);
    int n = (int)(d / 4.0f) + 1;
    for (int i = 1; i < n; i++) {
        float t = (float)i / (float)n;
        if (sightBlockAt(x0 + dx * t, y0 + dy * t)) return 0;
    }
    return 1;
}
static float castRay(float x, float y, float a, float maxd) {
    float cx = cosf(a), cy = sinf(a);
    for (float d = 4; d < maxd; d += 4)
        if (sightBlockAt(x + cx * d, y + cy * d)) return d;
    return maxd;
}
static int boxFree(float x, float y, float r) {
    return !solidAtPx(x - r, y - r) && !solidAtPx(x + r, y - r) && !solidAtPx(x - r, y + r) && !solidAtPx(x + r, y + r);
}
static void moveBody(float *x, float *y, float dx, float dy, float r) {
    if (boxFree(*x + dx, *y, r)) *x += dx;
    if (boxFree(*x, *y + dy, r)) *y += dy;
}
static int roomOf(int tx, int ty) {
    int rx = tx / 20, ry = ty / 20;
    if (rx < 0) rx = 0;
    if (rx > 2) rx = 2;
    if (ry < 0) ry = 0;
    if (ry > 1) ry = 1;
    return ry * 3 + rx;
}
static int freeTile(int tx, int ty) {
    for (int dy = -1; dy <= 1; dy++)
        for (int dx = -1; dx <= 1; dx++)
            if (solidTile(tileAt(tx + dx, ty + dy))) return 0;
    return tileAt(tx, ty) != T_EXIT;
}
static void roomBounds(int r, int *x0, int *y0, int *x1, int *y1) {
    int rx = r % 3, ry = r / 3;
    *x0 = rx * 20 + 1;
    *y0 = ry * 20 + 1;
    *x1 = rx * 20 + 19;
    *y1 = ry * 20 + 19;
    if (*x1 > MAPW - 2) *x1 = MAPW - 2;
    if (*y1 > MAPH - 2) *y1 = MAPH - 2;
}
static int randTileInRoom(int r, int *ox, int *oy) {
    int x0, y0, x1, y1;
    roomBounds(r, &x0, &y0, &x1, &y1);
    for (int i = 0; i < 300; i++) {
        int tx = x0 + 1 + irand(x1 - x0 - 1), ty = y0 + 1 + irand(y1 - y0 - 1);
        if (freeTile(tx, ty) && (!reachReady || reach[ty][tx])) { *ox = tx; *oy = ty; return 1; }
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* path finding (BFS on tiles)                                         */
/* ------------------------------------------------------------------ */
static int bfsQ[MAPW * MAPH], bfsPrev[MAPW * MAPH], bfsStamp[MAPW * MAPH], bfsTmp[MAPW * MAPH];
static int bfsMark = 0;

static int bfsPath(int sx, int sy, int tx, int ty, int *out, int maxn) {
    if (sx < 0 || sy < 0 || sx >= MAPW || sy >= MAPH || tx < 0 || ty < 0 || tx >= MAPW || ty >= MAPH) return 0;
    if (sx == tx && sy == ty) return 0;
    static const int dx4[4] = {1, -1, 0, 0}, dy4[4] = {0, 0, 1, -1};
    bfsMark++;
    int qh = 0, qt = 0, s = sy * MAPW + sx, t = ty * MAPW + tx, found = 0;
    bfsQ[qt++] = s;
    bfsStamp[s] = bfsMark;
    bfsPrev[s] = -1;
    while (qh < qt) {
        int c = bfsQ[qh++];
        if (c == t) { found = 1; break; }
        int cx = c % MAPW, cy = c / MAPW;
        for (int d = 0; d < 4; d++) {
            int nx = cx + dx4[d], ny = cy + dy4[d];
            if (nx < 0 || ny < 0 || nx >= MAPW || ny >= MAPH) continue;
            if (solidTile(tiles[ny][nx])) continue;
            int n = ny * MAPW + nx;
            if (bfsStamp[n] == bfsMark) continue;
            bfsStamp[n] = bfsMark;
            bfsPrev[n] = c;
            bfsQ[qt++] = n;
        }
    }
    if (!found) return 0;
    int n = 0;
    for (int c = t; c != s && c >= 0; c = bfsPrev[c]) bfsTmp[n++] = c;
    int cnt = n < maxn ? n : maxn;
    for (int i = 0; i < cnt; i++) out[i] = bfsTmp[n - 1 - i];
    return cnt;
}

static void floodReach(int sx, int sy) {
    static const int dx4[4] = {1, -1, 0, 0}, dy4[4] = {0, 0, 1, -1};
    memset(reach, 0, sizeof(reach));
    int qh = 0, qt = 0;
    bfsQ[qt++] = sy * MAPW + sx;
    reach[sy][sx] = 1;
    while (qh < qt) {
        int c = bfsQ[qh++], cx = c % MAPW, cy = c / MAPW;
        for (int d = 0; d < 4; d++) {
            int nx = cx + dx4[d], ny = cy + dy4[d];
            if (nx < 0 || ny < 0 || nx >= MAPW || ny >= MAPH || reach[ny][nx] || solidTile(tiles[ny][nx])) continue;
            reach[ny][nx] = 1;
            bfsQ[qt++] = ny * MAPW + nx;
        }
    }
    reachReady = 1;
}

static void snapFree(float *x, float *y) {
    int tx = (int)floorf(*x / TILE), ty = (int)floorf(*y / TILE);
    if (!solidTile(tileAt(tx, ty))) return;
    for (int r = 1; r < 5; r++)
        for (int dy = -r; dy <= r; dy++)
            for (int dx = -r; dx <= r; dx++)
                if (!solidTile(tileAt(tx + dx, ty + dy))) {
                    *x = (tx + dx) * TILE + 8;
                    *y = (ty + dy) * TILE + 8;
                    return;
                }
}

static void buildPath(Enemy *e) {
    e->pathLen = bfsPath((int)(e->x / TILE), (int)(e->y / TILE), (int)(e->gx / TILE), (int)(e->gy / TILE), e->path, PATHMAX);
    e->pathIdx = 0;
}
static void setGoal(Enemy *e, float gx, float gy) {
    snapFree(&gx, &gy);
    e->gx = gx;
    e->gy = gy;
    e->repathCount = 0;
    buildPath(e);
}

/* ------------------------------------------------------------------ */
/* gore / particles                                                    */
/* ------------------------------------------------------------------ */
static u32 bloodCol(void) {
    switch (irand(4)) {
    case 0: return RGBA(150, 0, 0, 255);
    case 1: return RGBA(120, 0, 6, 255);
    case 2: return RGBA(185, 12, 12, 255);
    default: return RGBA(90, 0, 0, 255);
    }
}
static void addDecal(float x, float y, float size) {
    if (solidAtPx(x, y)) return;
    Decal *d = &decals[decalIdx];
    d->x = x;
    d->y = y;
    d->w = (unsigned char)clampf(size * frange(0.7f, 1.4f), 1, 40);
    d->h = (unsigned char)clampf(size * frange(0.7f, 1.4f), 1, 40);
    d->c = (unsigned char)irand(4);
    decalIdx = (decalIdx + 1) % MAX_DECAL;
    if (decalCount < MAX_DECAL) decalCount++;
}
static void splat(float x, float y, float rad, int n) {
    for (int i = 0; i < n; i++) {
        float a = frange(0, 2 * PI), r = frand() * rad;
        addDecal(x + cosf(a) * r, y + sinf(a) * r, frange(1.5f, 5.0f));
    }
}
static void spawnPart(float x, float y, float vx, float vy, float life, float sz, u32 col, int kind) {
    static int idx = 0;
    for (int k = 0; k < MAX_PART; k++) {
        int i = (idx + k) % MAX_PART;
        if (parts[i].life <= 0) {
            idx = i + 1;
            parts[i] = (Part){x, y, vx, vy, life, sz, col, kind};
            return;
        }
    }
}
static void bloodBurst(float x, float y, float ang, float spread, int n, float spd) {
    for (int i = 0; i < n; i++) {
        float a = ang + frange(-spread, spread), s = frange(spd * 0.25f, spd);
        spawnPart(x, y, cosf(a) * s, sinf(a) * s, frange(0.25f, 0.75f), frange(1.0f, 2.8f), bloodCol(), 0);
    }
}
static void gibBurst(float x, float y, int n) {
    for (int i = 0; i < n; i++) {
        float a = frange(0, 2 * PI), s = frange(40, 150);
        u32 c = irand(4) == 0 ? RGBA(225, 215, 190, 255) : RGBA(170, 30, 35, 255);
        spawnPart(x, y, cosf(a) * s, sinf(a) * s, frange(0.5f, 1.1f), frange(2.0f, 4.0f), c, 2);
    }
}
static void glassBurst(float x, float y, int n) {
    for (int i = 0; i < n; i++) {
        float a = frange(0, 2 * PI), s = frange(30, 130);
        spawnPart(x, y, cosf(a) * s, sinf(a) * s, frange(0.4f, 1.0f), frange(1.0f, 2.2f), RGBA(170, 235, 190, 230), 1);
    }
}
static void addRing(float x, float y, float maxr) {
    for (int i = 0; i < MAX_RING; i++)
        if (!rings[i].active) {
            rings[i] = (Ring){x, y, 0, maxr, 0, 1};
            return;
        }
}

static void updateParts(void) {
    for (int i = 0; i < MAX_PART; i++) {
        Part *p = &parts[i];
        if (p->life <= 0) continue;
        float nx = p->x + p->vx * DT, ny = p->y + p->vy * DT;
        if (solidAtPx(nx, ny)) { p->vx = -p->vx * 0.3f; p->vy = -p->vy * 0.3f; }
        else { p->x = nx; p->y = ny; }
        p->vx *= 0.93f;
        p->vy *= 0.93f;
        p->life -= DT;
        if (p->kind == 2 && (rnd() & 7) == 0) addDecal(p->x, p->y, 2.2f);
        if (p->life <= 0 && p->kind == 0) addDecal(p->x, p->y, p->sz * 1.3f);
    }
    for (int i = 0; i < MAX_RING; i++)
        if (rings[i].active) {
            rings[i].t += DT;
            rings[i].r = rings[i].maxr * clampf(rings[i].t / 0.55f, 0, 1);
            if (rings[i].t > 0.9f) rings[i].active = 0;
        }
}

/* ------------------------------------------------------------------ */
/* noise / alerts                                                      */
/* ------------------------------------------------------------------ */
static void makeNoise(float x, float y, float r) {
    addRing(x, y, r);
    for (int i = 0; i < MAX_EN; i++) {
        Enemy *e = &en[i];
        if (!e->active || e->state == S_DEAD || e->state == S_CHASE) continue;
        float d = dist2(e->x, e->y, x, y);
        if (!los(e->x, e->y, x, y)) d *= 1.7f;
        if (d < r) {
            e->state = S_INVEST;
            if (e->aware < 0.15f) e->aware = 0.15f;
            e->alertIcon = 1.4f;
            setGoal(e, x + frange(-10, 10), y + frange(-10, 10));
        }
    }
}

static void startChase(Enemy *e) {
    if (e->state == S_CHASE) return;
    e->state = S_CHASE;
    e->aware = 1;
    e->alertIcon = 1.6f;
    if (e->atkT < 0.45f) e->atkT = 0.45f;
    e->aimT = 0;
    e->repathT = 0;
    alerts++;
    for (int i = 0; i < MAX_EN; i++) {
        Enemy *o = &en[i];
        if (o == e || !o->active || o->state == S_DEAD || o->state == S_CHASE) continue;
        float d = dist2(o->x, o->y, e->x, e->y);
        if (d < 150 || (d < 230 && los(o->x, o->y, e->x, e->y))) {
            o->state = S_INVEST;
            o->aware = 0.4f;
            o->alertIcon = 1.4f;
            setGoal(o, P.x + frange(-12, 12), P.y + frange(-12, 12));
        }
    }
}

/* ------------------------------------------------------------------ */
/* player damage / enemy kill                                          */
/* ------------------------------------------------------------------ */
static void hurtPlayer(float dmg, float fx, float fy) {
    if (gstate != ST_PLAY) return;
    P.hp -= dmg;
    P.hurtT = 0.4f;
    shake = 4;
    float a = atan2f(P.y - fy, P.x - fx);
    bloodBurst(P.x, P.y, a, 0.6f, 10, 120);
    splat(P.x, P.y, 8, 4);
    if (P.hp <= 0) {
        P.hp = 0;
        gstate = ST_DEAD;
        bloodBurst(P.x, P.y, 0, 3.14f, 60, 160);
        gibBurst(P.x, P.y, 12);
        splat(P.x, P.y, 20, 30);
        if (score > bestScore) bestScore = score;
    }
}

static void killEnemy(Enemy *e, float ang, int gore, int stealth) {
    e->state = S_DEAD;
    e->deathT = 0;
    e->spurt = gore >= 2 ? 1.1f : 0.35f;
    e->spurtAng = ang;
    e->hp = 0;
    bloodBurst(e->x, e->y, ang, 0.7f, 18 + gore * 12, 150);
    splat(e->x, e->y, 10 + gore * 5, 6 + gore * 6);
    if (gore >= 3) gibBurst(e->x, e->y, 10);
    kills++;
    if (stealth) stealthKills++;
}

/* ------------------------------------------------------------------ */
/* level generation                                                    */
/* ------------------------------------------------------------------ */
static void addPickup(int type, int room) {
    int tx, ty;
    if (!randTileInRoom(room, &tx, &ty)) return;
    for (int i = 0; i < MAX_PICK; i++)
        if (!pk[i].active) {
            pk[i] = (Pickup){1, type, tx * TILE + 8.0f, ty * TILE + 8.0f, frand() * 6};
            return;
        }
}

static void genLevel(int lvl) {
    rngState = 12345u + (u32)lvl * 7919u;
    reachReady = 0;
    memset(tiles, 0, sizeof(tiles));
    memset(en, 0, sizeof(en));
    memset(pk, 0, sizeof(pk));
    memset(parts, 0, sizeof(parts));
    memset(prj, 0, sizeof(prj));
    memset(rings, 0, sizeof(rings));
    memset(roomSeen, 0, sizeof(roomSeen));
    memset(roomDark, 0, sizeof(roomDark));
    decalCount = 0;
    decalIdx = 0;

    for (int x = 0; x < MAPW; x++) tiles[0][x] = tiles[MAPH - 1][x] = T_WALL;
    for (int y = 0; y < MAPH; y++) tiles[y][0] = tiles[y][MAPW - 1] = T_WALL;
    for (int y = 0; y < MAPH; y++) tiles[y][20] = tiles[y][40] = T_WALL;
    for (int x = 0; x < MAPW; x++) tiles[20][x] = T_WALL;

    for (int band = 0; band < 2; band++)
        for (int w = 20; w <= 40; w += 20) {
            int y0 = band * 20 + 3 + irand(12);
            for (int k = 0; k < 3; k++) tiles[y0 + k][w] = T_FLOOR;
        }
    for (int band = 0; band < 3; band++) {
        int x0 = band * 20 + 3 + irand(12);
        for (int k = 0; k < 3; k++) tiles[20][x0 + k] = T_FLOOR;
    }

    /* dark rooms */
    int nd = lvl >= 3 ? 3 : 2;
    for (int i = 0; i < nd; i++) roomDark[1 + irand(4)] = 1;

    for (int r = 0; r < 6; r++) {
        int x0, y0, x1, y1;
        roomBounds(r, &x0, &y0, &x1, &y1);
        /* partial wall */
        if (irand(10) < 7) {
            int horiz = irand(2);
            if (horiz) {
                int sx = x0 + 4 + irand(4), sy = y0 + 5 + irand(y1 - y0 - 9);
                for (int k = 0; k < 6; k++) tiles[sy][sx + k] = T_WALL;
            } else {
                int sx = x0 + 5 + irand(x1 - x0 - 9), sy = y0 + 4 + irand(4);
                for (int k = 0; k < 6; k++) tiles[sy + k][sx] = T_WALL;
            }
        }
        /* crates */
        int nc = 4 + irand(5);
        for (int c = 0; c < nc; c++) {
            int w = 1 + irand(2), h = 1 + irand(2);
            int spanx = (x1 - 1) - (x0 + 1) + 1 - w + 1, spany = (y1 - 1) - (y0 + 1) + 1 - h + 1;
            if (spanx < 1 || spany < 1) continue;
            int tx = x0 + 1 + irand(spanx), ty = y0 + 1 + irand(spany);
            if (r == 0 && tx < 9 && ty < 9) continue;
            if (r == 5 && tx + w > 50 && ty + h > 31) continue;
            for (int yy = 0; yy < h; yy++)
                for (int xx = 0; xx < w; xx++)
                    if (tiles[ty + yy][tx + xx] == T_FLOOR) tiles[ty + yy][tx + xx] = T_CRATE;
        }
        if (roomDark[r])
            for (int y = y0; y <= y1; y++)
                for (int x = x0; x <= x1; x++)
                    if (tiles[y][x] == T_FLOOR) tiles[y][x] = T_DARK;
    }
    for (int y = 35; y <= 37; y++)
        for (int x = 55; x <= 57; x++) tiles[y][x] = T_EXIT;

    floodReach(3, 3);

    /* player */
    P.x = 3 * TILE + 8;
    P.y = 3 * TILE + 8;
    P.face = 0.6f;
    roomSeen[0] = 1;

    /* enemies */
    int n = 5 + lvl * 2;
    if (n > 20) n = 20;
    float gunP = 0.15f + lvl * 0.1f;
    if (gunP > 0.5f) gunP = 0.5f;
    totalGuards = 0;
    for (int i = 0; i < n; i++) {
        int room = i % 6, tx, ty, ok = 0;
        for (int tries = 0; tries < 30 && !ok; tries++) {
            if (!randTileInRoom(room, &tx, &ty)) break;
            if (dist2(tx * TILE, ty * TILE, P.x, P.y) > 170) ok = 1;
        }
        if (!ok) continue;
        Enemy *e = &en[totalGuards++];
        memset(e, 0, sizeof(*e));
        e->active = 1;
        e->type = frand() < gunP ? 1 : 0;
        e->hp = e->type ? 50 : 65;
        e->x = tx * TILE + 8;
        e->y = ty * TILE + 8;
        e->hx = e->x;
        e->hy = e->y;
        e->face = frange(0, 2 * PI);
        e->state = S_PATROL;
        int ox = tx, oy = ty;
        for (int t2 = 0; t2 < 20; t2++) {
            if (randTileInRoom(room, &ox, &oy) && dist2(ox, oy, tx, ty) > 6) break;
        }
        e->wx = ox * TILE + 8;
        e->wy = oy * TILE + 8;
        e->goingB = 1;
        e->wait = frange(0, 2);
        setGoal(e, e->wx, e->wy);
    }

    /* pickups */
    for (int i = 0; i < 6 + lvl; i++) addPickup(P_BOTTLE, i % 6);
    addPickup(P_BOTTLE, 0);
    addPickup(P_BOTTLE, 0);
    for (int i = 0; i < 3; i++) addPickup(P_MED, 1 + irand(5));
    addPickup(P_AMMO, 1 + irand(3));
    addPickup(P_AMMO, 3 + irand(3));
    if (!P.has[2]) addPickup(P_BAT, 1 + irand(2));
}

static void resetInventory(void) {
    memset(&P, 0, sizeof(P));
    P.hp = 100;
    P.has[0] = 1;
    P.has[1] = 1;
    P.bottles = 3;
    P.medkits = 1;
}

static void startLevel(int lvl) {
    float hp = P.hp;
    genLevel(lvl);
    P.hp = hp > 0 ? hp : 100;
    P.atkT = P.execT = P.hurtT = P.swing = P.charge = 0;
    kills = stealthKills = alerts = 0;
    levelTime = 0;
    shake = 0;
    gstate = ST_PLAY;
    anyChase = anySeen = 0;
    setMsg("LEVEL %d: %s", lvl, LEVEL_NAME[(lvl - 1) % 6]);
}

/* ------------------------------------------------------------------ */
/* player actions                                                      */
/* ------------------------------------------------------------------ */
static void throwBottle(float tx, float ty) {
    if (P.bottles <= 0 || P.bottleCD > 0 || gstate != ST_PLAY || P.execT > 0) return;
    float d = dist2(P.x, P.y, tx, ty);
    if (d > 260) {
        tx = P.x + (tx - P.x) / d * 260;
        ty = P.y + (ty - P.y) / d * 260;
        d = 260;
    }
    for (int i = 0; i < MAX_PROJ; i++)
        if (!prj[i].active) {
            prj[i] = (Proj){1, 0, P.x, P.y, P.x, P.y, tx, ty, 0, d / 230.0f + 0.2f, 0, 0, 0, 0};
            P.bottles--;
            P.bottleCD = 0.6f;
            P.swing = 0.2f;
            P.touchX = tx;
            P.touchY = ty;
            P.touchT = 0.5f;
            return;
        }
}

static void shatterBottle(float x, float y) {
    glassBurst(x, y, 16);
    splat(x, y, 4, 2);
    makeNoise(x, y, 175);
    for (int i = 0; i < MAX_EN; i++) {
        Enemy *e = &en[i];
        if (!e->active || e->state == S_DEAD) continue;
        if (dist2(e->x, e->y, x, y) < 10) {
            e->hp -= 14;
            e->hitFlash = 0.2f;
            bloodBurst(e->x, e->y, frange(0, 6.28f), 3.14f, 10, 90);
            if (e->hp <= 0) { killEnemy(e, frange(0, 6.28f), 1, 0); score += 40; setMsg("BOTTLED +40"); }
            else { startChase(e); }
        }
    }
}

static void fireProjectile(float x, float y, float ang, float spd) {
    for (int i = 0; i < MAX_PROJ; i++)
        if (!prj[i].active) {
            prj[i] = (Proj){1, 1, x, y, x, y, 0, 0, 0, 0, cosf(ang) * spd, sinf(ang) * spd, 1.2f, 0};
            return;
        }
}

static void shootPistol(void) {
    if (P.ammo <= 0) { setMsg("*click* OUT OF AMMO"); P.atkT = 0.3f; return; }
    P.ammo--;
    P.atkT = W_CD[3];
    P.swing = 0.12f;
    shake = 5;
    flashT = 0.06f;
    float cx = cosf(P.face), cy = sinf(P.face);
    float hx = P.x, hy = P.y;
    Enemy *hit = NULL;
    for (float d = 6; d < 300; d += 3) {
        hx = P.x + cx * d;
        hy = P.y + cy * d;
        if (sightBlockAt(hx, hy)) break;
        for (int i = 0; i < MAX_EN; i++) {
            Enemy *e = &en[i];
            if (e->active && e->state != S_DEAD && dist2(e->x, e->y, hx, hy) < 7) { hit = e; break; }
        }
        if (hit) break;
    }
    tracerX0 = P.x + cx * 8;
    tracerY0 = P.y + cy * 8;
    tracerX1 = hx;
    tracerY1 = hy;
    tracerT = 0.07f;
    makeNoise(P.x, P.y, W_NOISE[3]);
    if (hit) {
        int unaware = hit->state != S_CHASE;
        hit->hp -= W_DMG[3] * (unaware ? 1.5f : 1.0f);
        hit->hitFlash = 0.15f;
        bloodBurst(hit->x, hit->y, P.face, 0.5f, 22, 190);
        splat(hit->x, hit->y, 8, 6);
        if (hit->hp <= 0) { killEnemy(hit, P.face, 2, 0); score += 60; setMsg("HEADSHOT +60"); }
        else startChase(hit);
    } else {
        spawnPart(hx, hy, 0, 0, 0.2f, 2, RGBA(255, 220, 120, 255), 1);
    }
}

static void doExecution(Enemy *e) {
    int w = P.weapon;
    if (w > 2) w = 2;
    P.execT = execMax;
    P.execName = EXEC_NAME[w];
    P.atkT = execMax;
    P.face = atan2f(e->y - P.y, e->x - P.x);
    killEnemy(e, P.face, w + 1, 1);
    int pts = 100 + 50 * w;
    score += pts;
    makeNoise(P.x, P.y, w == 2 ? 75 : 22);
    shake = w == 2 ? 9 : 4;
    setMsg("%s  +%d", EXEC_NAME[w], pts);
    if (w == 1) { bloodBurst(e->x, e->y, P.face, 0.25f, 40, 200); }
}

static void playerAttack(void) {
    if (P.atkT > 0 || P.execT > 0) return;
    int w = P.weapon;
    if (w == 3) { shootPistol(); return; }

    /* execution from behind */
    Enemy *tgt = NULL;
    float best = 1e9f;
    for (int i = 0; i < MAX_EN; i++) {
        Enemy *e = &en[i];
        if (!e->active || e->state == S_DEAD || e->state == S_CHASE) continue;
        float d = dist2(P.x, P.y, e->x, e->y);
        if (d < 30 && d < best) {
            float ex = cosf(e->face), ey = sinf(e->face);
            float px = (P.x - e->x) / (d + 0.001f), py = (P.y - e->y) / (d + 0.001f);
            float toE = atan2f(e->y - P.y, e->x - P.x);
            if (ex * px + ey * py < 0.35f && fabsf(angDiff(P.face, toE)) < 1.2f) { best = d; tgt = e; }
        }
    }
    if (tgt) { doExecution(tgt); return; }

    P.atkT = W_CD[w];
    P.swing = 0.2f;
    makeNoise(P.x, P.y, W_NOISE[w]);
    int hitAny = 0;
    for (int i = 0; i < MAX_EN; i++) {
        Enemy *e = &en[i];
        if (!e->active || e->state == S_DEAD) continue;
        float d = dist2(P.x, P.y, e->x, e->y);
        float toE = atan2f(e->y - P.y, e->x - P.x);
        if (d < W_RANGE[w] + 5 && fabsf(angDiff(P.face, toE)) < 1.1f) {
            hitAny = 1;
            float mult = e->state == S_CHASE ? 1.0f : 1.8f;
            e->hp -= W_DMG[w] * mult;
            e->hitFlash = 0.2f;
            moveBody(&e->x, &e->y, cosf(toE) * 5, sinf(toE) * 5, 5);
            bloodBurst(e->x, e->y, toE, 0.6f, 14 + w * 8, 150);
            splat(e->x, e->y, 7, 4);
            shake = 3 + w * 2;
            if (e->hp <= 0) {
                int stealth = e->state != S_CHASE;
                killEnemy(e, toE, w + 1, stealth);
                score += 50 + 25 * w;
                setMsg("%s KILL +%d", WNAME[w], 50 + 25 * w);
            } else {
                startChase(e);
            }
        }
    }
    if (!hitAny) {
        /* mutilate corpses */
        for (int i = 0; i < MAX_EN; i++) {
            Enemy *e = &en[i];
            if (!e->active || e->state != S_DEAD) continue;
            if (dist2(P.x, P.y, e->x, e->y) < W_RANGE[w] + 8 && e->mutil < 8) {
                e->mutil++;
                float a = atan2f(e->y - P.y, e->x - P.x);
                bloodBurst(e->x, e->y, a, 1.2f, 20, 140);
                splat(e->x, e->y, 12, 8);
                if (w == 2 || e->mutil % 3 == 0) gibBurst(e->x, e->y, 4);
                score += 5;
                shake = 3;
                break;
            }
        }
    }
}

/* ------------------------------------------------------------------ */
/* enemy AI                                                            */
/* ------------------------------------------------------------------ */
static int followPath(Enemy *e, float speed) {
    if (e->pathIdx >= e->pathLen) {
        if (dist2(e->x, e->y, e->gx, e->gy) > 20 && e->repathCount < 3) {
            e->repathCount++;
            buildPath(e);
            return 0;
        }
        return 1;
    }
    int c = e->path[e->pathIdx];
    float tx = (c % MAPW) * TILE + 8.0f, ty = (c / MAPW) * TILE + 8.0f;
    float dx = tx - e->x, dy = ty - e->y;
    float d = sqrtf(dx * dx + dy * dy);
    if (d < 2.5f) { e->pathIdx++; return 0; }
    turnTo(&e->face, atan2f(dy, dx), 0.14f);
    float step = speed * DT;
    if (step > d) step = d;
    moveBody(&e->x, &e->y, dx / d * step, dy / d * step, 5);
    return 0;
}

static void updateEnemy(Enemy *e) {
    if (!e->active) return;
    if (e->state == S_DEAD) {
        e->deathT += DT;
        if (e->spurt > 0) {
            e->spurt -= DT;
            float a = e->spurtAng + frange(-0.9f, 0.9f);
            spawnPart(e->x, e->y, cosf(a) * frange(20, 90), sinf(a) * frange(20, 90), frange(0.2f, 0.5f), frange(1, 2.2f), bloodCol(), 0);
            if ((rnd() & 3) == 0) addDecal(e->x + frange(-6, 6), e->y + frange(-6, 6), frange(2, 5));
        }
        e->vis = (dist2(P.x, P.y, e->x, e->y) < 250 && los(P.x, P.y, e->x, e->y)) || dist2(P.x, P.y, e->x, e->y) < 40;
        return;
    }
    e->t += DT;
    if (e->hitFlash > 0) e->hitFlash -= DT;
    if (e->atkT > 0) e->atkT -= DT;
    if (e->alertIcon > 0) e->alertIcon -= DT;

    float dx = P.x - e->x, dy = P.y - e->y;
    float dist = sqrtf(dx * dx + dy * dy);
    float toP = atan2f(dy, dx);

    /* visibility for player's eyes */
    int inDark = tileAt((int)(e->x / TILE), (int)(e->y / TILE)) == T_DARK;
    e->vis = dist < 40 || (dist < (inDark ? 95 : 260) && los(P.x, P.y, e->x, e->y));

    /* sight */
    float range = e->type ? 190.0f : 165.0f;
    float vis = 1.0f;
    if (P.sneak) vis *= 0.55f;
    if (P.sprint) vis *= 1.25f;
    if (tileAt((int)(P.x / TILE), (int)(P.y / TILE)) == T_DARK) vis *= (P.sneak ? 0.38f : 0.58f);
    range *= vis;
    int seen = 0;
    if (P.hp > 0 && dist < range) {
        float ad = fabsf(angDiff(e->face, toP));
        if ((ad < FOV * 0.5f || dist < 16) && los(e->x, e->y, P.x, P.y)) seen = 1;
    }
    e->seen = seen;
    if (seen) {
        e->lastX = P.x;
        e->lastY = P.y;
        e->lastSeenT = 0;
        float closeness = 1.0f - dist / range;
        if (closeness < 0) closeness = 0;
        if (e->state == S_CHASE) e->aware = 1;
        else e->aware += (0.7f + 2.6f * closeness) * DT;
    } else {
        e->lastSeenT += DT;
        if (e->state != S_CHASE) e->aware -= 0.18f * DT;
    }
    e->aware = clampf(e->aware, 0, 1);

    /* finding dead bodies */
    if (e->state != S_CHASE) {
        for (int i = 0; i < MAX_EN; i++) {
            Enemy *c = &en[i];
            if (!c->active || c->state != S_DEAD || c->found) continue;
            float d = dist2(e->x, e->y, c->x, c->y);
            if (d < 130 && fabsf(angDiff(e->face, atan2f(c->y - e->y, c->x - e->x))) < FOV * 0.5f && los(e->x, e->y, c->x, c->y)) {
                c->found = 1;
                e->state = S_INVEST;
                e->aware = 0.5f;
                e->alertIcon = 1.6f;
                setGoal(e, c->x, c->y);
                break;
            }
        }
    }

    if (e->aware >= 1.0f && e->state != S_CHASE) startChase(e);

    switch (e->state) {
    case S_PATROL:
        if (e->aware > 0.3f) { e->state = S_SUSPECT; e->timer = 0; break; }
        if (e->wait > 0) {
            e->wait -= DT;
            e->face += sinf(e->t * 1.3f) * 0.012f;
            break;
        }
        if (followPath(e, 32)) {
            e->wait = 1.2f + frand() * 1.8f;
            e->goingB = !e->goingB;
            if (e->goingB) setGoal(e, e->wx, e->wy);
            else setGoal(e, e->hx, e->hy);
        }
        break;
    case S_SUSPECT:
        turnTo(&e->face, atan2f(e->lastY - e->y, e->lastX - e->x), 0.09f);
        if (e->aware < 0.12f) {
            e->state = S_INVEST;
            setGoal(e, e->lastX, e->lastY);
        }
        break;
    case S_INVEST:
        if (e->aware > 0.3f) { e->state = S_SUSPECT; break; }
        if (followPath(e, 48)) {
            e->state = S_SEARCH;
            e->timer = 3.5f;
            e->spin = frand() < 0.5f ? -1.0f : 1.0f;
        }
        break;
    case S_SEARCH:
        e->timer -= DT;
        e->face += e->spin * 1.5f * DT;
        if (e->aware > 0.3f) { e->state = S_SUSPECT; break; }
        if (e->timer <= 0) {
            e->state = S_PATROL;
            e->goingB = 0;
            e->wait = 0;
            e->aware = 0;
            setGoal(e, e->hx, e->hy);
        }
        break;
    case S_CHASE: {
        if (P.hp <= 0) { e->state = S_PATROL; break; }
        e->repathT -= DT;
        if (seen) e->aimT += DT;
        else e->aimT = 0;
        if (e->type == 1 && seen && dist < 210) {
            turnTo(&e->face, toP, 0.2f);
            if (e->aimT > 0.5f && e->atkT <= 0) {
                e->atkT = 1.1f;
                float a = toP + frange(-0.09f, 0.09f);
                fireProjectile(e->x + cosf(a) * 8, e->y + sinf(a) * 8, a, 230);
                makeNoise(e->x, e->y, 260);
                spawnPart(e->x + cosf(a) * 9, e->y + sinf(a) * 9, 0, 0, 0.08f, 3, RGBA(255, 220, 120, 255), 1);
            }
        } else if (seen && dist < 90 && los(e->x, e->y, P.x, P.y)) {
            turnTo(&e->face, toP, 0.2f);
            if (dist > 18) moveBody(&e->x, &e->y, dx / dist * 62 * DT, dy / dist * 62 * DT, 5);
            if (e->type == 0 && dist < 24 && e->atkT <= 0) {
                e->atkT = 0.9f;
                hurtPlayer(11, e->x, e->y);
                makeNoise(e->x, e->y, 40);
            }
        } else {
            if (e->repathT <= 0) {
                e->repathT = 0.3f;
                setGoal(e, seen ? P.x : e->lastX, seen ? P.y : e->lastY);
            }
            followPath(e, 62);
        }
        if (e->lastSeenT > 6.0f) {
            e->state = S_SEARCH;
            e->timer = 5;
            e->aware = 0.3f;
            e->spin = 1;
        }
        break;
    }
    default: break;
    }
}

static void updateProjectiles(void) {
    for (int i = 0; i < MAX_PROJ; i++) {
        Proj *p = &prj[i];
        if (!p->active) continue;
        if (p->kind == 0) {
            p->t += DT / p->dur;
            p->rot += 0.4f;
            float nx = p->sx + (p->tx - p->sx) * p->t, ny = p->sy + (p->ty - p->sy) * p->t;
            if (sightBlockAt(nx, ny)) { shatterBottle(p->x, p->y); p->active = 0; continue; }
            p->x = nx;
            p->y = ny;
            if (p->t >= 1) { shatterBottle(p->x, p->y); p->active = 0; }
        } else {
            p->x += p->vx * DT;
            p->y += p->vy * DT;
            p->life -= DT;
            if (p->life <= 0 || sightBlockAt(p->x, p->y)) {
                spawnPart(p->x, p->y, 0, 0, 0.15f, 2, RGBA(200, 200, 200, 255), 1);
                p->active = 0;
                continue;
            }
            if (gstate == ST_PLAY && dist2(p->x, p->y, P.x, P.y) < 7) {
                hurtPlayer(12, p->x - p->vx, p->y - p->vy);
                p->active = 0;
            }
        }
    }
}

/* ------------------------------------------------------------------ */
/* world update                                                        */
/* ------------------------------------------------------------------ */
static void updateWorld(u32 kD, u32 kH, u32 kU, circlePosition cp, touchPosition tp) {
    levelTime += DT;
    if (P.atkT > 0) P.atkT -= DT;
    if (P.swing > 0) P.swing -= DT;
    if (P.hurtT > 0) P.hurtT -= DT;
    if (P.bottleCD > 0) P.bottleCD -= DT;
    if (P.touchT > 0) P.touchT -= DT;
    if (shake > 0) shake -= 20 * DT;
    if (shake < 0) shake = 0;
    if (flashT > 0) flashT -= DT;
    if (tracerT > 0) tracerT -= DT;
    if (msgT > 0) msgT -= DT;

    if (gstate == ST_PLAY) {
        if (P.execT > 0) {
            P.execT -= DT;
        } else {
            /* movement */
            float ax = 0, ay = 0;
            if (abs(cp.dx) > 18 || abs(cp.dy) > 18) { ax = cp.dx / 156.0f; ay = -cp.dy / 156.0f; }
            if (kH & KEY_DLEFT) ax = -1;
            if (kH & KEY_DRIGHT) ax = 1;
            if (kH & KEY_DUP) ay = -1;
            if (kH & KEY_DDOWN) ay = 1;
            float mag = sqrtf(ax * ax + ay * ay);
            if (mag > 1) { ax /= mag; ay /= mag; mag = 1; }
            P.moving = mag > 0.1f;
            P.sneak = (kH & KEY_L) ? 1 : 0;
            P.sprint = ((kH & KEY_B) && P.moving && !P.sneak) ? 1 : 0;
            float spd = P.sneak ? 28 : (P.sprint ? 92 : 58);
            if (P.charge > 0) spd *= 0.6f;
            if (P.moving) {
                moveBody(&P.x, &P.y, ax * spd * DT * (mag > 0.4f ? 1 : mag * 2.0f), ay * spd * DT * (mag > 0.4f ? 1 : mag * 2.0f), 5);
                turnTo(&P.face, atan2f(ay, ax), 0.3f);
                P.stepT -= DT;
                if (P.stepT <= 0) {
                    P.stepT = P.sprint ? 0.25f : 0.4f;
                    if (P.sprint) makeNoise(P.x, P.y, 125);
                    else if (!P.sneak) makeNoise(P.x, P.y, 55);
                    else makeNoise(P.x, P.y, 14);
                }
            }
            /* actions */
            if (kD & KEY_A) playerAttack();
            if (kD & KEY_R) {
                int w = P.weapon;
                for (int k = 0; k < 4; k++) {
                    w = (w + 1) % 4;
                    if (P.has[w]) break;
                }
                P.weapon = w;
            }
            if ((kD & KEY_X) && P.medkits > 0 && P.hp < 100) {
                P.medkits--;
                P.hp = clampf(P.hp + 45, 0, 100);
                setMsg("MEDKIT USED");
            }
            if (kH & KEY_Y) P.charge = clampf(P.charge + DT / 0.9f, 0, 1);
            if (kU & KEY_Y) {
                float d = 40 + P.charge * 220;
                throwBottle(P.x + cosf(P.face) * d, P.y + sinf(P.face) * d);
                P.charge = 0;
            }
            /* touch */
            if (kD & KEY_TOUCH) {
                int tx = tp.px, ty = tp.py;
                if (tx >= 40 && tx < 280 && ty >= 6 && ty < 166) {
                    throwBottle((tx - 40) * 4.0f, (ty - 6) * 4.0f);
                } else if (ty >= 172 && ty < 206) {
                    int b = (tx - 15) / 58;
                    if (tx >= 15 && b >= 0 && b < 4 && P.has[b]) P.weapon = b;
                    if (tx >= 15 && b == 4 && P.medkits > 0 && P.hp < 100) {
                        P.medkits--;
                        P.hp = clampf(P.hp + 45, 0, 100);
                        setMsg("MEDKIT USED");
                    }
                }
            }
        }
        /* pickups */
        for (int i = 0; i < MAX_PICK; i++) {
            Pickup *p = &pk[i];
            if (!p->active) continue;
            p->t += DT;
            if (dist2(p->x, p->y, P.x, P.y) < 11) {
                p->active = 0;
                if (p->type == P_BOTTLE) { if (P.bottles < 9) P.bottles++; setMsg("BOTTLE (%d)", P.bottles); }
                if (p->type == P_MED) { if (P.medkits < 5) P.medkits++; setMsg("MEDKIT - press X"); }
                if (p->type == P_AMMO) { P.has[3] = 1; P.ammo += 6; setMsg("PISTOL AMMO +6 (LOUD!)"); }
                if (p->type == P_BAT) { P.has[2] = 1; P.weapon = 2; setMsg("BASEBALL BAT - heavy and loud"); }
            }
        }
        /* rooms seen */
        roomSeen[roomOf((int)(P.x / TILE), (int)(P.y / TILE))] = 1;
        /* exit */
        if (tileAt((int)(P.x / TILE), (int)(P.y / TILE)) == T_EXIT) {
            gstate = ST_WIN;
            winBonus = 0;
            if (alerts == 0) winBonus += 500;
            int tb = 180 - (int)levelTime;
            if (tb > 0) winBonus += tb * 3;
            winBonus += stealthKills * 40;
            score += winBonus + 200;
            if (score > bestScore) bestScore = score;
        }
    }

    for (int i = 0; i < MAX_EN; i++) updateEnemy(&en[i]);
    anyChase = anySeen = 0;
    for (int i = 0; i < MAX_EN; i++) {
        if (!en[i].active || en[i].state == S_DEAD) continue;
        if (en[i].state == S_CHASE) anyChase = 1;
        if (en[i].seen && en[i].aware > 0.1f) anySeen = 1;
    }
    updateProjectiles();
    updateParts();
}

/* ------------------------------------------------------------------ */
/* drawing helpers                                                     */
/* ------------------------------------------------------------------ */
static void drawText(const char *s, float x, float y, float sc, u32 col, int al) {
    C2D_Text t;
    C2D_TextParse(&t, g_buf, s);
    C2D_TextOptimize(&t);
    float w, h;
    C2D_TextGetDimensions(&t, sc, sc, &w, &h);
    if (al == 1) x -= w * 0.5f;
    else if (al == 2) x -= w;
    C2D_DrawText(&t, C2D_WithColor, x, y, Z, sc, sc, col);
}
static void drawTextS(const char *s, float x, float y, float sc, u32 col, int al) {
    drawText(s, x + 1, y + 1, sc, RGBA(0, 0, 0, 230), al);
    drawText(s, x, y, sc, col, al);
}
static void rect(float x, float y, float w, float h, u32 c) { C2D_DrawRectSolid(x, y, Z, w, h, c); }
static void circ(float x, float y, float r, u32 c) { C2D_DrawCircleSolid(x, y, Z, r, c); }
static void line(float x0, float y0, float x1, float y1, float th, u32 c) { C2D_DrawLine(x0, y0, c, x1, y1, c, th, Z); }
static void ringLine(float x, float y, float r, u32 c) {
    for (int i = 0; i < 20; i++) {
        float a0 = i * 2 * PI / 20, a1 = (i + 1) * 2 * PI / 20;
        line(x + cosf(a0) * r, y + sinf(a0) * r, x + cosf(a1) * r, y + sinf(a1) * r, 1, c);
    }
}

static void drawPerson(float x, float y, float face, u32 body, u32 skin, u32 hair, int weapon, float swing, int flash) {
    float cx = cosf(face), cy = sinf(face), px = -cy, py = cx;
    circ(x, y + 2, 6.5f, RGBA(0, 0, 0, 80));
    circ(x, y, 6, flash ? RGBA(255, 255, 255, 255) : body);
    /* arms + weapon */
    float wa = face;
    if (swing > 0) wa = face + (-1.1f + 2.2f * (1.0f - swing / 0.2f));
    else wa = face + 0.5f;
    float hx = x + cosf(wa) * 7, hy = y + sinf(wa) * 7;
    float lx = x + cosf(face - 0.6f) * 6.5f, ly = y + sinf(face - 0.6f) * 6.5f;
    switch (weapon) {
    case 0:
        circ(hx, hy, 2.2f, skin);
        circ(lx, ly, 2.2f, skin);
        break;
    case 1:
        circ(hx, hy, 2.0f, skin);
        line(hx, hy, hx + cosf(wa) * 9, hy + sinf(wa) * 9, 1.6f, RGBA(215, 220, 230, 255));
        break;
    case 2:
        circ(hx, hy, 2.0f, skin);
        line(hx, hy, hx + cosf(wa) * 15, hy + sinf(wa) * 15, 3.2f, RGBA(150, 100, 50, 255));
        break;
    default:
        circ(hx, hy, 2.0f, skin);
        line(hx, hy, hx + cosf(face) * 9, hy + sinf(face) * 9, 2.2f, RGBA(30, 30, 35, 255));
        break;
    }
    /* head */
    circ(x, y, 3.8f, skin);
    circ(x - cx * 1.3f, y - cy * 1.3f, 3.0f, hair);
    circ(x + cx * 2.6f + px * 1.4f, y + cy * 2.6f + py * 1.4f, 0.8f, RGBA(0, 0, 0, 255));
    circ(x + cx * 2.6f - px * 1.4f, y + cy * 2.6f - py * 1.4f, 0.8f, RGBA(0, 0, 0, 255));
}

static void drawCorpse(Enemy *e, float ox, float oy) {
    float x = e->x - ox, y = e->y - oy;
    float pr = 4.0f + clampf(e->deathT * 5.0f, 0, 9.0f) + e->mutil * 0.8f;
    circ(x, y, pr, RGBA(110, 0, 0, 215));
    circ(x + 2, y + 1, pr * 0.65f, RGBA(150, 5, 5, 215));
    float a = e->spurtAng;
    u32 body = e->type ? RGBA(40, 50, 95, 255) : RGBA(105, 45, 40, 255);
    if (e->mutil < 5) {
        line(x - cosf(a) * 9, y - sinf(a) * 9, x + cosf(a) * 4, y + sinf(a) * 4, 7, body);
        circ(x + cosf(a) * 8, y + sinf(a) * 8, 3.6f, RGBA(225, 180, 150, 255));
    } else {
        for (int k = 0; k < 4; k++) circ(x + cosf(a + k * 1.7f) * 8, y + sinf(a + k * 1.7f) * 8, 3, k & 1 ? body : RGBA(170, 30, 35, 255));
    }
    if (e->mutil > 0) circ(x + 3, y - 3, 2, RGBA(220, 210, 190, 255));
}

static void drawCone(Enemy *e, float ox, float oy) {
    float range = e->type ? 190.0f : 165.0f;
    u32 c0, c1;
    if (e->state == S_CHASE) { c0 = RGBA(255, 40, 40, 90); c1 = RGBA(255, 40, 40, 8); }
    else if (e->state == S_SUSPECT || e->state == S_INVEST || e->state == S_SEARCH) { c0 = RGBA(255, 160, 30, 80); c1 = RGBA(255, 160, 30, 8); }
    else { c0 = RGBA(255, 240, 150, 60); c1 = RGBA(255, 240, 150, 6); }
    int N = 8;
    float px = 0, py = 0;
    for (int i = 0; i <= N; i++) {
        float a = e->face - FOV * 0.5f + FOV * i / N;
        float d = castRay(e->x, e->y, a, range);
        float qx = e->x - ox + cosf(a) * d, qy = e->y - oy + sinf(a) * d;
        if (i > 0) C2D_DrawTriangle(e->x - ox, e->y - oy, c0, px, py, c1, qx, qy, c1, Z);
        px = qx;
        py = qy;
    }
}

/* ------------------------------------------------------------------ */
/* top screen                                                          */
/* ------------------------------------------------------------------ */
static const u8 ROOMCOL[6][3] = {{66, 60, 54}, {56, 64, 56}, {68, 56, 56}, {54, 58, 70}, {66, 64, 48}, {52, 54, 54}};

static void drawVignette(void) {
    u32 a = RGBA(0, 0, 0, 170), z = RGBA(0, 0, 0, 0);
    C2D_DrawRectangle(0, 0, Z, 60, TOP_H, a, z, a, z);
    C2D_DrawRectangle(TOP_W - 60, 0, Z, 60, TOP_H, z, a, z, a);
    C2D_DrawRectangle(0, 0, Z, TOP_W, 40, a, a, z, z);
    C2D_DrawRectangle(0, TOP_H - 40, Z, TOP_W, 40, z, z, a, a);
}

static void drawHUD(void) {
    /* health */
    rect(8, 8, 104, 12, RGBA(0, 0, 0, 170));
    rect(10, 10, 100 * P.hp / 100.0f, 8, P.hp > 35 ? RGBA(200, 30, 30, 255) : RGBA(255, 60, 40, 255));
    drawTextS("HEALTH", 12, 7, 0.4f, RGBA(255, 255, 255, 255), 0);
    /* noise */
    rect(8, 24, 104, 8, RGBA(0, 0, 0, 170));
    float nl = P.moving ? (P.sprint ? 1.0f : (P.sneak ? 0.1f : 0.45f)) : 0.0f;
    if (P.atkT > 0.2f) nl = 0.8f;
    rect(10, 26, 100 * nl, 4, nl > 0.7f ? RGBA(255, 70, 40, 255) : RGBA(240, 210, 70, 255));
    drawTextS("NOISE", 12, 22, 0.32f, RGBA(255, 255, 255, 255), 0);
    /* weapon */
    char b[64];
    if (P.weapon == 3) snprintf(b, sizeof(b), "%s  %d", WNAME[3], P.ammo);
    else snprintf(b, sizeof(b), "%s", WNAME[P.weapon]);
    drawTextS(b, 8, 36, 0.5f, RGBA(255, 235, 200, 255), 0);
    snprintf(b, sizeof(b), "BOTTLES %d", P.bottles);
    drawTextS(b, 8, 50, 0.42f, RGBA(150, 235, 170, 255), 0);
    /* score */
    snprintf(b, sizeof(b), "%d", score);
    drawTextS(b, TOP_W - 8, 6, 0.55f, RGBA(255, 255, 255, 255), 2);
    /* status */
    const char *st = "HIDDEN";
    u32 sc = RGBA(110, 255, 140, 255);
    if (anyChase) { st = "HUNTED"; sc = RGBA(255, 60, 60, 255); }
    else if (anySeen) { st = "SPOTTED?"; sc = RGBA(255, 190, 50, 255); }
    else if (tileAt((int)(P.x / TILE), (int)(P.y / TILE)) == T_DARK) { st = "IN SHADOWS"; sc = RGBA(140, 190, 255, 255); }
    drawTextS(st, TOP_W - 8, 24, 0.5f, sc, 2);
    /* message */
    if (msgT > 0) drawTextS(msg, TOP_W / 2, TOP_H - 34, 0.5f, RGBA(255, 255, 255, (int)clampf(msgT * 255, 0, 255)), 1);
    /* charge bar */
    if (P.charge > 0) {
        rect(TOP_W / 2 - 25, TOP_H / 2 + 20, 50, 5, RGBA(0, 0, 0, 180));
        rect(TOP_W / 2 - 24, TOP_H / 2 + 21, 48 * P.charge, 3, RGBA(150, 235, 170, 255));
    }
}

static void renderTop(void) {
    if (gstate == ST_TITLE) {
        rect(0, 0, TOP_W, TOP_H, RGBA(14, 4, 6, 255));
        for (int i = 0; i < 40; i++) {
            float len = 20 + 60 * (0.5f + 0.5f * sinf(i * 1.7f + globalT * 0.6f)) + (i * 37 % 40);
            rect(i * 10 + 2, 0, 5, len, RGBA(130, 0, 0, 255));
            circ(i * 10 + 4.5f, len, 3.5f, RGBA(130, 0, 0, 255));
        }
        drawText("BLOODLINE", TOP_W / 2 + 3, 62 + 3, 1.7f, RGBA(0, 0, 0, 255), 1);
        drawText("BLOODLINE", TOP_W / 2, 62, 1.7f, RGBA(230, 20, 20, 255), 1);
        drawTextS("a stealth slasher for 2DS / 3DS", TOP_W / 2, 122, 0.55f, RGBA(230, 220, 210, 255), 1);
        drawTextS("sneak. throw bottles. execute. get out.", TOP_W / 2, 140, 0.45f, RGBA(200, 160, 150, 255), 1);
        if (((int)(globalT * 2)) % 2 == 0) drawTextS("PRESS START", TOP_W / 2, 175, 0.7f, RGBA(255, 255, 255, 255), 1);
        char b[48];
        snprintf(b, sizeof(b), "BEST SCORE: %d", bestScore);
        drawTextS(b, TOP_W / 2, 210, 0.42f, RGBA(255, 210, 120, 255), 1);
        drawTextS("18+  EXTREME VIOLENCE", 6, 224, 0.35f, RGBA(255, 80, 80, 255), 0);
        return;
    }

    float sh = shake > 0 ? shake : 0;
    camX = clampf(P.x - TOP_W / 2, 0, MAPW * TILE - TOP_W);
    camY = clampf(P.y - TOP_H / 2, 0, MAPH * TILE - TOP_H);
    float ox = floorf(camX + (sh ? frange(-sh, sh) * 0.5f : 0)), oy = floorf(camY + (sh ? frange(-sh, sh) * 0.5f : 0));
    rect(0, 0, TOP_W, TOP_H, RGBA(8, 8, 10, 255));

    int tx0 = (int)(ox / TILE) - 1, ty0 = (int)(oy / TILE) - 1;
    if (tx0 < 0) tx0 = 0;
    if (ty0 < 0) ty0 = 0;
    int tx1 = tx0 + TOP_W / TILE + 3, ty1 = ty0 + TOP_H / TILE + 3;
    if (tx1 > MAPW) tx1 = MAPW;
    if (ty1 > MAPH) ty1 = MAPH;

    for (int ty = ty0; ty < ty1; ty++)
        for (int tx = tx0; tx < tx1; tx++) {
            int t = tiles[ty][tx];
            float sx = tx * TILE - ox, sy = ty * TILE - oy;
            const u8 *rc = ROOMCOL[roomOf(tx, ty)];
            int chk = (tx + ty) & 1;
            if (t == T_WALL) {
                rect(sx, sy, TILE, TILE, RGBA(24, 24, 32, 255));
                rect(sx + 1, sy + 1, TILE - 2, TILE - 4, RGBA(52, 52, 66, 255));
                rect(sx + 1, sy + 1, TILE - 2, 3, RGBA(78, 78, 94, 255));
            } else {
                int dk = t == T_DARK;
                rect(sx, sy, TILE, TILE, RGBA(rc[0] - chk * 6, rc[1] - chk * 6, rc[2] - chk * 6, 255));
                if (t == T_CRATE) {
                    rect(sx + 1, sy + 1, TILE - 2, TILE - 2, RGBA(104, 70, 36, 255));
                    rect(sx + 2, sy + 2, TILE - 4, TILE - 4, RGBA(132, 92, 48, 255));
                    line(sx + 2, sy + 2, sx + TILE - 2, sy + TILE - 2, 1, RGBA(90, 60, 30, 255));
                    line(sx + TILE - 2, sy + 2, sx + 2, sy + TILE - 2, 1, RGBA(90, 60, 30, 255));
                } else if (t == T_EXIT) {
                    float pu = 0.5f + 0.5f * sinf(globalT * 4);
                    rect(sx, sy, TILE, TILE, RGBA(30, 140 + (int)(60 * pu), 60, 255));
                }
                (void)dk;
            }
        }

    /* decals */
    for (int i = 0; i < decalCount; i++) {
        Decal *d = &decals[i];
        float sx = d->x - ox, sy = d->y - oy;
        if (sx < -20 || sy < -20 || sx > TOP_W + 20 || sy > TOP_H + 20) continue;
        static const u8 DC[4][3] = {{120, 0, 0}, {95, 0, 4}, {140, 8, 8}, {70, 0, 0}};
        rect(sx - d->w * 0.5f, sy - d->h * 0.5f, d->w, d->h, RGBA(DC[d->c][0], DC[d->c][1], DC[d->c][2], 235));
    }

    /* pickups */
    for (int i = 0; i < MAX_PICK; i++) {
        Pickup *p = &pk[i];
        if (!p->active) continue;
        float sx = p->x - ox, sy = p->y - oy + sinf(p->t * 3) * 1.2f;
        if (sx < -10 || sy < -10 || sx > TOP_W + 10 || sy > TOP_H + 10) continue;
        if (!los(P.x, P.y, p->x, p->y) && dist2(P.x, P.y, p->x, p->y) > 30) continue;
        switch (p->type) {
        case P_BOTTLE:
            rect(sx - 2, sy - 3, 4, 7, RGBA(70, 190, 100, 255));
            rect(sx - 1, sy - 6, 2, 4, RGBA(70, 190, 100, 255));
            break;
        case P_MED:
            rect(sx - 5, sy - 4, 10, 8, RGBA(240, 240, 240, 255));
            rect(sx - 1, sy - 3, 2, 6, RGBA(210, 20, 20, 255));
            rect(sx - 3, sy - 1, 6, 2, RGBA(210, 20, 20, 255));
            break;
        case P_AMMO:
            rect(sx - 4, sy - 3, 8, 6, RGBA(220, 180, 40, 255));
            rect(sx - 3, sy - 2, 6, 1, RGBA(120, 90, 10, 255));
            break;
        default:
            line(sx - 6, sy + 4, sx + 6, sy - 4, 3.5f, RGBA(160, 105, 50, 255));
            break;
        }
    }

    /* corpses */
    for (int i = 0; i < MAX_EN; i++)
        if (en[i].active && en[i].state == S_DEAD && en[i].vis) drawCorpse(&en[i], ox, oy);

    /* vision cones */
    for (int i = 0; i < MAX_EN; i++) {
        Enemy *e = &en[i];
        if (e->active && e->state != S_DEAD && e->vis) drawCone(e, ox, oy);
    }

    /* enemies */
    for (int i = 0; i < MAX_EN; i++) {
        Enemy *e = &en[i];
        if (!e->active || e->state == S_DEAD || !e->vis) continue;
        float sx = e->x - ox, sy = e->y - oy;
        if (sx < -20 || sy < -20 || sx > TOP_W + 20 || sy > TOP_H + 20) continue;
        u32 body = e->type ? RGBA(40, 55, 120, 255) : RGBA(120, 55, 45, 255);
        drawPerson(sx, sy, e->face, body, RGBA(230, 185, 150, 255), e->type ? RGBA(25, 25, 30, 255) : RGBA(70, 45, 25, 255),
                   e->type ? 3 : 2, e->atkT > 0.65f ? (e->atkT - 0.65f) / 0.25f * 0.2f : 0, e->hitFlash > 0);
        if (e->aware > 0.03f && e->state != S_CHASE) {
            rect(sx - 8, sy - 14, 16, 3, RGBA(0, 0, 0, 180));
            rect(sx - 7, sy - 13, 14 * e->aware, 1, e->aware > 0.5f ? RGBA(255, 120, 30, 255) : RGBA(255, 230, 80, 255));
        }
        if (e->state == S_CHASE) drawTextS("!", sx, sy - 28, 0.8f, RGBA(255, 40, 40, 255), 1);
        else if (e->state == S_SUSPECT || e->state == S_INVEST) drawTextS("?", sx, sy - 28, 0.8f, RGBA(255, 210, 50, 255), 1);
    }

    /* player */
    if (gstate != ST_DEAD) {
        drawPerson(P.x - ox, P.y - oy, P.face, RGBA(28, 28, 34, 255), RGBA(235, 190, 155, 255), RGBA(40, 25, 15, 255), P.weapon, P.swing > 0 ? P.swing : 0, P.hurtT > 0.3f);
        /* aim reticle for bottle */
        if (P.charge > 0) {
            float d = 40 + P.charge * 220;
            float rx = P.x + cosf(P.face) * d - ox, ry = P.y + sinf(P.face) * d - oy;
            ringLine(rx, ry, 6, RGBA(150, 235, 170, 220));
            line(rx - 3, ry, rx + 3, ry, 1, RGBA(150, 235, 170, 220));
            line(rx, ry - 3, rx, ry + 3, 1, RGBA(150, 235, 170, 220));
        }
    }

    /* projectiles */
    for (int i = 0; i < MAX_PROJ; i++) {
        Proj *p = &prj[i];
        if (!p->active) continue;
        float sx = p->x - ox, sy = p->y - oy;
        if (p->kind == 0) {
            float h = sinf(p->t * PI) * 16;
            circ(sx, sy, 2.5f, RGBA(0, 0, 0, 90));
            line(sx - cosf(p->rot) * 3, sy - h - sinf(p->rot) * 3, sx + cosf(p->rot) * 3, sy - h + sinf(p->rot) * 3, 2.5f, RGBA(90, 220, 130, 255));
        } else {
            circ(sx, sy, 1.8f, RGBA(255, 230, 120, 255));
        }
    }
    if (tracerT > 0) line(tracerX0 - ox, tracerY0 - oy, tracerX1 - ox, tracerY1 - oy, 1.3f, RGBA(255, 240, 160, 230));

    /* particles */
    for (int i = 0; i < MAX_PART; i++) {
        Part *p = &parts[i];
        if (p->life <= 0) continue;
        float sx = p->x - ox, sy = p->y - oy;
        if (sx < -6 || sy < -6 || sx > TOP_W + 6 || sy > TOP_H + 6) continue;
        rect(sx - p->sz * 0.5f, sy - p->sz * 0.5f, p->sz, p->sz, p->col);
    }

    /* noise rings in world */
    for (int i = 0; i < MAX_RING; i++)
        if (rings[i].active) {
            int al = (int)(110 * (1.0f - rings[i].t / 0.9f));
            if (al > 0) ringLine(rings[i].x - ox, rings[i].y - oy, rings[i].r, RGBA(255, 255, 255, al));
        }

    /* darkness */
    for (int ty = ty0; ty < ty1; ty++)
        for (int tx = tx0; tx < tx1; tx++)
            if (tiles[ty][tx] == T_DARK) rect(tx * TILE - ox, ty * TILE - oy, TILE, TILE, RGBA(0, 0, 12, 125));

    drawVignette();

    if (P.hurtT > 0) rect(0, 0, TOP_W, TOP_H, RGBA(200, 0, 0, (int)(P.hurtT * 220)));
    if (P.hp < 30 && gstate == ST_PLAY) rect(0, 0, TOP_W, TOP_H, RGBA(120, 0, 0, (int)(30 + 25 * sinf(globalT * 8))));
    if (flashT > 0) rect(0, 0, TOP_W, TOP_H, RGBA(255, 240, 200, 70));

    /* execution cinematic */
    if (P.execT > 0) {
        float k = clampf(sinf(P.execT / execMax * PI) * 1.6f, 0, 1);
        rect(0, 0, TOP_W, 34 * k, RGBA(0, 0, 0, 255));
        rect(0, TOP_H - 34 * k, TOP_W, 34 * k, RGBA(0, 0, 0, 255));
        rect(0, 0, TOP_W, TOP_H, RGBA(120, 0, 0, (int)(50 * k)));
        if (P.execName) drawTextS(P.execName, TOP_W / 2, TOP_H - 28 * k, 0.65f, RGBA(255, 60, 60, 255), 1);
    }

    if (gstate == ST_PLAY || gstate == ST_PAUSE) drawHUD();

    if (gstate == ST_PAUSE) {
        rect(0, 0, TOP_W, TOP_H, RGBA(0, 0, 0, 160));
        drawTextS("PAUSED", TOP_W / 2, 80, 1.0f, RGBA(255, 255, 255, 255), 1);
        drawTextS("START: resume    SELECT: quit to Home Menu", TOP_W / 2, 130, 0.45f, RGBA(220, 220, 220, 255), 1);
    }
    if (gstate == ST_DEAD) {
        rect(0, 0, TOP_W, TOP_H, RGBA(60, 0, 0, 140));
        drawText("YOU'RE DEAD", TOP_W / 2 + 2, 62, 1.2f, RGBA(0, 0, 0, 255), 1);
        drawText("YOU'RE DEAD", TOP_W / 2, 60, 1.2f, RGBA(230, 20, 20, 255), 1);
        char b[64];
        snprintf(b, sizeof(b), "SCORE %d   KILLS %d", score, kills);
        drawTextS(b, TOP_W / 2, 120, 0.55f, RGBA(255, 255, 255, 255), 1);
        drawTextS("START: retry level    SELECT: quit", TOP_W / 2, 160, 0.45f, RGBA(230, 200, 200, 255), 1);
    }
    if (gstate == ST_WIN) {
        rect(0, 0, TOP_W, TOP_H, RGBA(0, 20, 0, 150));
        drawTextS("LEVEL COMPLETE", TOP_W / 2, 36, 1.0f, RGBA(120, 255, 140, 255), 1);
        char b[96];
        snprintf(b, sizeof(b), "Kills %d  (stealth %d)    Alarms %d", kills, stealthKills, alerts);
        drawTextS(b, TOP_W / 2, 90, 0.5f, RGBA(255, 255, 255, 255), 1);
        snprintf(b, sizeof(b), "Time %ds   Bonus +%d", (int)levelTime, winBonus + 200);
        drawTextS(b, TOP_W / 2, 110, 0.5f, RGBA(255, 255, 255, 255), 1);
        if (alerts == 0) drawTextS("GHOST BONUS +500", TOP_W / 2, 132, 0.55f, RGBA(255, 220, 90, 255), 1);
        snprintf(b, sizeof(b), "SCORE %d", score);
        drawTextS(b, TOP_W / 2, 158, 0.7f, RGBA(255, 255, 255, 255), 1);
        drawTextS("START: next level", TOP_W / 2, 196, 0.5f, RGBA(200, 255, 200, 255), 1);
    }
}

/* ------------------------------------------------------------------ */
/* bottom screen                                                       */
/* ------------------------------------------------------------------ */
static void renderBottom(void) {
    rect(0, 0, 320, 240, RGBA(12, 12, 16, 255));
    if (gstate == ST_TITLE || gstate == ST_PAUSE) {
        drawTextS("CONTROLS", 160, 8, 0.7f, RGBA(230, 40, 40, 255), 1);
        const char *l[] = {"Circle Pad / D-Pad ... move",
                           "L (hold) ............ SNEAK (quiet, hard to see)",
                           "B (hold) ............ sprint (LOUD)",
                           "A ................... attack / EXECUTE from behind",
                           "Y (hold+release) .... throw bottle (distraction)",
                           "Touch radar ......... throw bottle there",
                           "R / touch buttons ... change weapon",
                           "X ................... use medkit",
                           "START ............... pause    SELECT: exit"};
        for (int i = 0; i < 9; i++) drawTextS(l[i], 10, 40 + i * 17, 0.42f, RGBA(225, 225, 225, 255), 0);
        drawTextS("Guards hear noise & see cones. Hide in dark rooms.", 160, 200, 0.4f, RGBA(255, 190, 120, 255), 1);
        drawTextS("Reach the green EXIT in the south-east room.", 160, 216, 0.4f, RGBA(120, 255, 150, 255), 1);
        return;
    }

    /* radar */
    const float RX = 40, RY = 6;
    rect(RX - 2, RY - 2, 244, 164, RGBA(60, 70, 60, 255));
    rect(RX, RY, 240, 160, RGBA(4, 10, 6, 255));
    static const int RCX[6] = {0, 20, 40, 0, 20, 40}, RCY[6] = {0, 0, 0, 20, 20, 20};
    for (int r = 0; r < 6; r++)
        if (roomSeen[r]) {
            rect(RX + RCX[r] * 4, RY + RCY[r] * 4, 80, 80, RGBA(14, 36, 20, 255));
            if (roomDark[r]) rect(RX + RCX[r] * 4, RY + RCY[r] * 4, 80, 80, RGBA(0, 0, 30, 120));
        }
    for (int ty = 0; ty < MAPH; ty++)
        for (int tx = 0; tx < MAPW; tx++) {
            int t = tiles[ty][tx];
            if (t != T_WALL && t != T_CRATE && t != T_EXIT) continue;
            int seen = roomSeen[roomOf(tx, ty)] || roomSeen[roomOf(tx - 1, ty)] || roomSeen[roomOf(tx, ty - 1)] || roomSeen[roomOf(tx - 1, ty - 1)];
            if (!seen) continue;
            u32 c = t == T_WALL ? RGBA(90, 130, 100, 255) : (t == T_CRATE ? RGBA(70, 60, 40, 255) : RGBA(60, 255, 100, 255));
            rect(RX + tx * 4, RY + ty * 4, 4, 4, c);
        }
    /* pickups */
    for (int i = 0; i < MAX_PICK; i++)
        if (pk[i].active && roomSeen[roomOf((int)(pk[i].x / TILE), (int)(pk[i].y / TILE))]) {
            u32 c = pk[i].type == P_BOTTLE ? RGBA(90, 220, 130, 255) : (pk[i].type == P_MED ? RGBA(255, 255, 255, 255) : RGBA(230, 190, 60, 255));
            rect(RX + pk[i].x / 4 - 1, RY + pk[i].y / 4 - 1, 2, 2, c);
        }
    /* corpses + enemies */
    for (int i = 0; i < MAX_EN; i++) {
        Enemy *e = &en[i];
        if (!e->active) continue;
        float rx = RX + e->x / 4, ry = RY + e->y / 4;
        if (e->state == S_DEAD) {
            if (e->found || e->vis) { line(rx - 2, ry - 2, rx + 2, ry + 2, 1, RGBA(160, 20, 20, 255)); line(rx + 2, ry - 2, rx - 2, ry + 2, 1, RGBA(160, 20, 20, 255)); }
            continue;
        }
        if (!e->vis) continue;
        u32 c = e->state == S_CHASE ? RGBA(255, 40, 40, 255) : (e->state == S_PATROL ? RGBA(255, 230, 90, 255) : RGBA(255, 150, 30, 255));
        circ(rx, ry, 2.5f, c);
        line(rx, ry, rx + cosf(e->face) * 6, ry + sinf(e->face) * 6, 1, c);
    }
    /* noise rings */
    for (int i = 0; i < MAX_RING; i++)
        if (rings[i].active) {
            int al = (int)(220 * (1.0f - rings[i].t / 0.9f));
            if (al > 0) ringLine(RX + rings[i].x / 4, RY + rings[i].y / 4, rings[i].r / 4, RGBA(255, 255, 255, al));
        }
    /* throw range */
    ringLine(RX + P.x / 4, RY + P.y / 4, 65, RGBA(90, 220, 130, 60));
    /* player */
    float prx = RX + P.x / 4, pry = RY + P.y / 4;
    circ(prx, pry, 3, RGBA(60, 255, 120, 255));
    line(prx, pry, prx + cosf(P.face) * 8, pry + sinf(P.face) * 8, 1.5f, RGBA(60, 255, 120, 255));
    if (P.touchT > 0) {
        float tx = RX + P.touchX / 4, ty = RY + P.touchY / 4;
        ringLine(tx, ty, 3 + (0.5f - P.touchT) * 10, RGBA(255, 255, 255, 200));
    }
    drawText("RADAR - tap to throw a bottle", RX + 120, RY + 146, 0.33f, RGBA(120, 170, 130, 200), 1);

    /* weapon buttons */
    for (int i = 0; i < 5; i++) {
        float bx = 15 + i * 58;
        int avail = i < 4 ? P.has[i] : P.medkits > 0;
        int sel = i < 4 && P.weapon == i;
        rect(bx, 172, 54, 34, sel ? RGBA(150, 20, 20, 255) : (avail ? RGBA(48, 48, 56, 255) : RGBA(26, 26, 30, 255)));
        rect(bx + 1, 173, 52, 32, sel ? RGBA(90, 10, 10, 255) : RGBA(24, 24, 30, 255));
        char b[24];
        if (i < 4) snprintf(b, sizeof(b), "%s", WNAME[i]);
        else snprintf(b, sizeof(b), "MEDKIT");
        drawText(b, bx + 27, 175, 0.4f, avail ? RGBA(255, 255, 255, 255) : RGBA(90, 90, 95, 255), 1);
        if (i == 3 && P.has[3]) snprintf(b, sizeof(b), "ammo %d", P.ammo);
        else if (i == 4) snprintf(b, sizeof(b), "x%d (X)", P.medkits);
        else if (i == 2 && P.has[2]) snprintf(b, sizeof(b), "loud");
        else if (i == 1) snprintf(b, sizeof(b), "silent");
        else if (i == 0) snprintf(b, sizeof(b), "weak");
        else snprintf(b, sizeof(b), "-");
        drawText(b, bx + 27, 189, 0.34f, RGBA(180, 180, 190, 255), 1);
    }
    char b[128];
    int alive = 0;
    for (int i = 0; i < MAX_EN; i++)
        if (en[i].active && en[i].state != S_DEAD) alive++;
    snprintf(b, sizeof(b), "LVL %d   GUARDS %d/%d   BOTTLES %d   SCORE %d", level, alive, totalGuards, P.bottles, score);
    drawTextS(b, 160, 211, 0.4f, RGBA(255, 235, 200, 255), 1);
    const char *hint = "Sneak (L) behind a guard and press A to execute";
    if (anyChase) hint = "They know where you are! Break line of sight.";
    else if (P.bottles > 0 && alive > 0 && ((int)(levelTime / 6)) % 3 == 1) hint = "Throw a bottle (Y / touch radar) to lure guards away";
    else if (((int)(levelTime / 6)) % 3 == 2) hint = "Reach the green EXIT in the south-east corner";
    drawTextS(hint, 160, 225, 0.36f, RGBA(180, 220, 255, 255), 1);
}

/* ------------------------------------------------------------------ */
/* main                                                                */
/* ------------------------------------------------------------------ */
static void newGame(void) {
    level = 1;
    score = 0;
    resetInventory();
    startLevel(level);
}

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;
    gfxInitDefault();
    C3D_Init(C3D_DEFAULT_CMDBUF_SIZE);
    C2D_Init(8192);
    C2D_Prepare();
    C3D_RenderTarget *top = C2D_CreateScreenTarget(GFX_TOP, GFX_LEFT);
    C3D_RenderTarget *bot = C2D_CreateScreenTarget(GFX_BOTTOM, GFX_LEFT);
    g_buf = C2D_TextBufNew(8192);

    rngState = (u32)osGetTime();
    resetInventory();
    genLevel(1);
    P.hp = 100;

    while (aptMainLoop()) {
        hidScanInput();
        u32 kD = hidKeysDown(), kH = hidKeysHeld(), kU = hidKeysUp();
        circlePosition cp = {0, 0};
        hidCircleRead(&cp);
        touchPosition tp = {0, 0};
        if (kH & KEY_TOUCH) hidTouchRead(&tp);

        globalT += DT;
        int quit = 0;
        switch (gstate) {
        case ST_TITLE:
            if (kD & KEY_START) newGame();
            if (kD & KEY_SELECT) quit = 1;
            break;
        case ST_PLAY:
            if (kD & KEY_START) { gstate = ST_PAUSE; break; }
            updateWorld(kD, kH, kU, cp, tp);
            break;
        case ST_PAUSE:
            if (kD & KEY_START) gstate = ST_PLAY;
            if (kD & KEY_SELECT) quit = 1;
            break;
        case ST_DEAD:
            updateWorld(0, 0, 0, cp, tp);
            if (kD & KEY_START) {
                int keepScore = score;
                resetInventory();
                score = keepScore > 300 ? keepScore - 300 : 0;
                startLevel(level);
            }
            if (kD & KEY_SELECT) quit = 1;
            break;
        case ST_WIN:
            updateWorld(0, 0, 0, cp, tp);
            if (kD & KEY_START) {
                level++;
                startLevel(level);
            }
            break;
        }
        if (quit) break;

        C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
        C2D_TextBufClear(g_buf);
        C2D_TargetClear(top, RGBA(0, 0, 0, 255));
        C2D_SceneBegin(top);
        renderTop();
        C2D_TargetClear(bot, RGBA(0, 0, 0, 255));
        C2D_SceneBegin(bot);
        renderBottom();
        C3D_FrameEnd(0);
    }

    C2D_TextBufDelete(g_buf);
    C2D_Fini();
    C3D_Fini();
    gfxExit();
    return 0;
}
