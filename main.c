/*
 * PSX Rooms - 4 interconnected rooms, tank controls, fixed cameras.
 * PlayStation 1 homebrew using PSn00bSDK.
 *
 * Coordinates are PS1 style: x = right, y = DOWN, z = forward.
 * So "up" in the world is negative Y. Angles: 4096 = full circle.
 *
 * Layout (top view, 1600 x 1600 units):
 *     room 0 | room 1
 *     -------+-------
 *     room 2 | room 3
 */

#include <stdint.h>
#include <stdio.h>
#include <psxapi.h>
#include <psxgpu.h>
#include <psxgte.h>
#include <psxpad.h>
#include <inline_c.h>

/* ---------- video ---------- */
#define SCREEN_XRES   320
#define SCREEN_YRES   240
#define OT_LENGTH     2048
#define BUFFER_LENGTH 49152

typedef struct {
	DISPENV  disp_env;
	DRAWENV  draw_env;
	uint32_t ot[OT_LENGTH];
	uint8_t  buffer[BUFFER_LENGTH];
} RenderBuffer;

static RenderBuffer buffers[2];
static RenderBuffer *cur;
static uint8_t *next_packet;
static int active_buffer;

static void init_context(void) {
	ResetGraph(0);

	SetDefDispEnv(&buffers[0].disp_env, 0, 0,           SCREEN_XRES, SCREEN_YRES);
	SetDefDrawEnv(&buffers[0].draw_env, 0, SCREEN_YRES, SCREEN_XRES, SCREEN_YRES);
	SetDefDispEnv(&buffers[1].disp_env, 0, SCREEN_YRES, SCREEN_XRES, SCREEN_YRES);
	SetDefDrawEnv(&buffers[1].draw_env, 0, 0,           SCREEN_XRES, SCREEN_YRES);

	for (int i = 0; i < 2; i++) {
		buffers[i].draw_env.isbg = 1;
		setRGB0(&buffers[i].draw_env, 30, 30, 70);
	}

	active_buffer = 0;
	cur = &buffers[0];
	next_packet = cur->buffer;
	ClearOTagR(cur->ot, OT_LENGTH);

	SetDispMask(1);
}

static void display(void) {
	DrawSync(0);
	VSync(0);

	RenderBuffer *draw_buffer = &buffers[active_buffer];
	DrawOTagEnv(&draw_buffer->ot[OT_LENGTH - 1], &draw_buffer->draw_env);
	PutDispEnv(&draw_buffer->disp_env);

	active_buffer ^= 1;
	cur = &buffers[active_buffer];
	next_packet = cur->buffer;
	ClearOTagR(cur->ot, OT_LENGTH);
}

/* ---------- pad ---------- */
static uint8_t pad_buff[2][34];

static void init_pad(void) {
	InitPAD(pad_buff[0], 34, pad_buff[1], 34);
	StartPAD();
	ChangeClearPAD(0);
}

/* ---------- world ---------- */
#define ROOM    800
#define MAP     (ROOM * 2)
#define WALL_H  420
#define TILE    200
#define NEAR    80      /* triangles closer than this to the camera are skipped */
#define PLAYER_R 50     /* collision radius */

typedef struct { int x0, z0, x1, z1; } Wall;   /* axis-aligned, x0<=x1, z0<=z1 */

/* Doors are 240 wide, centered in each room's wall (gap 280..520 / 1080..1320) */
static const Wall walls[] = {
	/* outer walls */
	{ 0, 0, MAP, 0 },
	{ 0, MAP, MAP, MAP },
	{ 0, 0, 0, MAP },
	{ MAP, 0, MAP, MAP },
	/* inner wall x = 800 */
	{ ROOM, 0,    ROOM, 280 },
	{ ROOM, 520,  ROOM, 1080 },
	{ ROOM, 1320, ROOM, MAP },
	/* inner wall z = 800 */
	{ 0,    ROOM, 280,  ROOM },
	{ 520,  ROOM, 1080, ROOM },
	{ 1320, ROOM, MAP,  ROOM },
};
#define NUM_WALLS ((int)(sizeof(walls) / sizeof(walls[0])))

static const uint8_t floor_col[4][2][3] = {
	{ {70, 80, 110}, {55, 65, 95} },   /* room 0: blue   */
	{ {110, 85, 60}, {95, 70, 48} },   /* room 1: brown  */
	{ {60, 100, 70}, {48, 85, 58} },   /* room 2: green  */
	{ {115, 60, 60}, {98, 48, 48} },   /* room 3: red    */
};

/* ---------- fixed cameras (one per room: index = rz*2 + rx) ---------- */
typedef struct { int px, py, pz; int tx, ty, tz; } Camera;

static const Camera cams[4] = {
	{   60, -380,   60,    480, -60,  480 },
	{ 1540, -380,   60,   1120, -60,  480 },
	{   60, -380, 1540,    480, -60, 1120 },
	{ 1540, -380, 1540,   1120, -60, 1120 },
};

static int vm[3][3];     /* camera rotation, 4096 = 1.0 */
static int view_t[3];    /* camera translation */

static int isqrt(int n) {
	int r = 0, b = 1 << 30;
	while (b > n) b >>= 2;
	while (b) {
		if (n >= r + b) { n -= r + b; r = (r >> 1) + b; }
		else r >>= 1;
		b >>= 2;
	}
	return r;
}

/* Look-at camera built directly from vectors (no angle sign conventions).
 * Camera space: x = right, y = down, z = forward (PS1 style). */
static void set_camera(const Camera *c) {
	int dx = c->tx - c->px;
	int dy = c->ty - c->py;
	int dz = c->tz - c->pz;
	int len = isqrt(dx * dx + dy * dy + dz * dz);
	if (len < 1) len = 1;

	int fx = dx * 4096 / len;
	int fy = dy * 4096 / len;
	int fz = dz * 4096 / len;

	int hl = isqrt(fx * fx + fz * fz);
	if (hl < 1) hl = 1;
	int rx = fz * 4096 / hl;       /* right = down x forward, normalized */
	int rz = -fx * 4096 / hl;

	int ux = fy * rz / 4096;       /* screen-down = forward x right */
	int uy = (fz * rx - fx * rz) / 4096;
	int uz = -fy * rx / 4096;

	vm[0][0] = rx; vm[0][1] = 0;  vm[0][2] = rz;
	vm[1][0] = ux; vm[1][1] = uy; vm[1][2] = uz;
	vm[2][0] = fx; vm[2][1] = fy; vm[2][2] = fz;

	for (int i = 0; i < 3; i++)
		view_t[i] = -(vm[i][0] * c->px + vm[i][1] * c->py + vm[i][2] * c->pz) / 4096;
}

/* model (rotate around Y + move) combined with the camera */
static void set_object(int ox, int oy, int oz, int ang) {
	int s = isin(ang), c = icos(ang);
	int om[3][3] = { { c, 0, s }, { 0, 4096, 0 }, { -s, 0, c } };
	MATRIX cm;

	for (int i = 0; i < 3; i++) {
		for (int j = 0; j < 3; j++)
			cm.m[i][j] = (vm[i][0] * om[0][j] + vm[i][1] * om[1][j] + vm[i][2] * om[2][j]) / 4096;
		cm.t[i] = view_t[i] + (vm[i][0] * ox + vm[i][1] * oy + vm[i][2] * oz) / 4096;
	}

	gte_SetRotMatrix(&cm);
	gte_SetTransMatrix(&cm);
}

/* ---------- drawing ---------- */
static SVECTOR V(int x, int y, int z) {
	SVECTOR s;
	s.vx = x; s.vy = y; s.vz = z; s.pad = 0;
	return s;
}

static int offscreen(POLY_F3 *p) {
	if (p->x0 < 0 && p->x1 < 0 && p->x2 < 0) return 1;
	if (p->x0 >= SCREEN_XRES && p->x1 >= SCREEN_XRES && p->x2 >= SCREEN_XRES) return 1;
	if (p->y0 < 0 && p->y1 < 0 && p->y2 < 0) return 1;
	if (p->y0 >= SCREEN_YRES && p->y1 >= SCREEN_YRES && p->y2 >= SCREEN_YRES) return 1;
	/* GTE clamps around +-1024: skip garbage triangles */
	if (p->x0 > 1000 || p->x0 < -1000 || p->x1 > 1000 || p->x1 < -1000 ||
	    p->x2 > 1000 || p->x2 < -1000) return 1;
	if (p->y0 > 1000 || p->y0 < -1000 || p->y1 > 1000 || p->y1 < -1000 ||
	    p->y2 > 1000 || p->y2 < -1000) return 1;
	return 0;
}

/* floor: always drawn at the very back. bias < 0 pulls a polygon closer to the front. */
static void tri(SVECTOR *a, SVECTOR *b, SVECTOR *c,
                int r, int g, int bl, int bias, int is_floor) {
	int32_t z0, z1, z2;
	POLY_F3 *p;
	int otz;

	if (next_packet + sizeof(POLY_F3) > cur->buffer + BUFFER_LENGTH) return;

	gte_ldv3(a, b, c);
	gte_rtpt();
	gte_stsz3(&z0, &z1, &z2);
	if (z0 < NEAR || z1 < NEAR || z2 < NEAR) return;

	p = (POLY_F3 *)next_packet;
	gte_stsxy3(&p->x0, &p->x1, &p->x2);
	if (offscreen(p)) return;

	if (is_floor) otz = OT_LENGTH - 1;
	else {
		otz = (z0 + z1 + z2) / 6 + bias;
		if (otz < 0) otz = 0;
		if (otz > OT_LENGTH - 2) otz = OT_LENGTH - 2;
	}

	setPolyF3(p);
	setRGB0(p, r, g, bl);
	addPrim(&cur->ot[otz], p);
	next_packet += sizeof(POLY_F3);
}

static void quad(SVECTOR *a, SVECTOR *b, SVECTOR *c, SVECTOR *d,
                 int r, int g, int bl, int bias, int is_floor) {
	tri(a, b, c, r, g, bl, bias, is_floor);
	tri(a, c, d, r, g, bl, bias, is_floor);
}

static void draw_floor(void) {
	set_object(0, 0, 0, 0);
	for (int tz = 0; tz < MAP / TILE; tz++) {
		for (int tx = 0; tx < MAP / TILE; tx++) {
			int room = (tz >= ROOM / TILE) * 2 + (tx >= ROOM / TILE);
			const uint8_t *c = floor_col[room][(tx + tz) & 1];
			SVECTOR a = V(tx * TILE,       0, tz * TILE);
			SVECTOR b = V((tx + 1) * TILE, 0, tz * TILE);
			SVECTOR d = V((tx + 1) * TILE, 0, (tz + 1) * TILE);
			SVECTOR e = V(tx * TILE,       0, (tz + 1) * TILE);
			quad(&a, &b, &d, &e, c[0], c[1], c[2], 0, 1);
		}
	}
}

static void draw_wall(const Wall *w) {
	int along_x = (w->z0 == w->z1);
	int len = along_x ? (w->x1 - w->x0) : (w->z1 - w->z0);
	int n = (len + TILE - 1) / TILE;

	for (int i = 0; i < n; i++) {
		int a = len * i / n;
		int b = len * (i + 1) / n;
		for (int row = 0; row < 2; row++) {
			int ybot = -row * (WALL_H / 2);
			int ytop = -(row + 1) * (WALL_H / 2);
			int r = along_x ? 150 : 115;
			int g = along_x ? 140 : 105;
			int bl = along_x ? 125 : 95;
			SVECTOR v0, v1, v2, v3;

			if (row == 0) { r = r * 3 / 4; g = g * 3 / 4; bl = bl * 3 / 4; }

			if (along_x) {
				v0 = V(w->x0 + a, ybot, w->z0);
				v1 = V(w->x0 + b, ybot, w->z0);
				v2 = V(w->x0 + b, ytop, w->z0);
				v3 = V(w->x0 + a, ytop, w->z0);
			} else {
				v0 = V(w->x0, ybot, w->z0 + a);
				v1 = V(w->x0, ybot, w->z0 + b);
				v2 = V(w->x0, ytop, w->z0 + b);
				v3 = V(w->x0, ytop, w->z0 + a);
			}
			quad(&v0, &v1, &v2, &v3, r, g, bl, 0, 0);
		}
	}
}

static void draw_room(void) {
	set_object(0, 0, 0, 0);
	for (int i = 0; i < NUM_WALLS; i++)
		draw_wall(&walls[i]);
}

#define SH(c, k) ((c) * (k) / 100)

static void box(int x0, int x1, int y0, int y1, int z0, int z1,
                int r, int g, int b) {
	SVECTOR v[8];
	v[0] = V(x0, y0, z0); v[1] = V(x1, y0, z0);
	v[2] = V(x1, y0, z1); v[3] = V(x0, y0, z1);
	v[4] = V(x0, y1, z0); v[5] = V(x1, y1, z0);
	v[6] = V(x1, y1, z1); v[7] = V(x0, y1, z1);

	#define BIAS (-10)
	quad(&v[0], &v[1], &v[2], &v[3], SH(r,100), SH(g,100), SH(b,100), BIAS, 0); /* top   */
	quad(&v[3], &v[2], &v[6], &v[7], SH(r, 85), SH(g, 85), SH(b, 85), BIAS, 0); /* front */
	quad(&v[0], &v[1], &v[5], &v[4], SH(r, 60), SH(g, 60), SH(b, 60), BIAS, 0); /* back  */
	quad(&v[0], &v[3], &v[7], &v[4], SH(r, 70), SH(g, 70), SH(b, 70), BIAS, 0); /* left  */
	quad(&v[1], &v[2], &v[6], &v[5], SH(r, 75), SH(g, 75), SH(b, 75), BIAS, 0); /* right */
}

static void draw_player(int px, int pz, int ang) {
	set_object(px, 0, pz, ang);
	box(-40,  40, -150,    0, -30, 30, 200,  50,  50);  /* body */
	box(-22,  22, -195, -150, -22, 22, 230, 190, 150);  /* head */
	box(-10,  10, -180, -165,  22, 48, 255, 220,  40);  /* nose = facing direction */
}

/* ---------- collision ---------- */
static int blocked(int x, int z) {
	for (int i = 0; i < NUM_WALLS; i++) {
		const Wall *w = &walls[i];
		if (x > w->x0 - PLAYER_R && x < w->x1 + PLAYER_R &&
		    z > w->z0 - PLAYER_R && z < w->z1 + PLAYER_R)
			return 1;
	}
	return 0;
}

/* ---------- main ---------- */
int main(void) {
	int px = ROOM / 2, pz = ROOM / 2;   /* start in the middle of room 0 */
	int ang = 0;                        /* 0 = facing +z */

	init_context();
	init_pad();
	InitGeom();
	gte_SetGeomOffset(SCREEN_XRES / 2, SCREEN_YRES / 2);
	gte_SetGeomScreen(260);

	while (1) {
		PADTYPE *pad = (PADTYPE *)pad_buff[0];
		uint16_t btn = 0xFFFF;               /* buttons are active-low */
		if (pad->stat == 0) btn = pad->btn;

		int left  = !(btn & PAD_LEFT);
		int right = !(btn & PAD_RIGHT);
		int up    = !(btn & PAD_UP);
		int down  = !(btn & PAD_DOWN);

		/* tank controls */
		if (left)  ang -= 36;
		if (right) ang += 36;
		ang &= 4095;

		if (up || down) {
			int sp = up ? 7 : -4;
			int nx = px + (isin(ang) * sp) / 4096;
			int nz = pz + (icos(ang) * sp) / 4096;
			if (!blocked(nx, pz)) px = nx;
			if (!blocked(px, nz)) pz = nz;
		}

		int room = (pz >= ROOM) * 2 + (px >= ROOM);
		set_camera(&cams[room]);

		draw_floor();
		draw_room();
		draw_player(px, pz, ang);

		display();
	}
	return 0;
}
