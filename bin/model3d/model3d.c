/*****************************************************************************
 * model3d.c - simple 3D model viewer (raylib)
 *
 *   model3d [file ...]     opens the files; more can be dropped on the window
 *
 * Formats: obj gltf glb iqm vox m3d. Every model is scaled to fit a 2 unit box,
 * rests on the grid and gets its own slot in a row. Mouse only:
 *   left button   orbit
 *   right button  pan   (middle button too; pressing the wheel cycles
 *                 solid / wireframe / green wire with hidden faces occluded, no texture)
 *   wheel         zoom
 * Lit by one sun (directional light) over a dark gray background.
 *****************************************************************************/

#include "raylib.h"
#include "rlgl.h"
#include "raymath.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* raylib and windows.h clash on names (Rectangle, CloseWindow...), so the few
 * calls needed for the Unicode command line are declared by hand */
__declspec(dllimport) wchar_t *__stdcall GetCommandLineW(void);
__declspec(dllimport) wchar_t **__stdcall CommandLineToArgvW(const wchar_t *line, int *count);
__declspec(dllimport) int __stdcall WideCharToMultiByte(unsigned cp, unsigned long flags, const wchar_t *wide, int wlen,
                                                        char *out, int outlen, const char *def, int *used);
__declspec(dllimport) void *__stdcall LocalFree(void *mem);
__declspec(dllimport) void __stdcall glPolygonOffset(float factor, float units);
__declspec(dllimport) void __stdcall glEnable(unsigned cap);
__declspec(dllimport) void __stdcall glDisable(unsigned cap);

#define GL_POLYGON_OFFSET_FILL 0x8037

#define SLOT_WIDTH 3.0f  /* distance between models in the row */
#define FIT_SIZE   2.0f  /* the largest side of each model */
#define MSG_SECS   4.0

static const char *VS =
	"#version 330\n"
	"in vec3 vertexPosition;\n"
	"in vec2 vertexTexCoord;\n"
	"in vec3 vertexNormal;\n"
	"in vec4 vertexColor;\n"
	"uniform mat4 mvp;\n"
	"uniform mat4 matNormal;\n"
	"out vec2 fragTexCoord;\n"
	"out vec3 fragNormal;\n"
	"out vec4 fragColor;\n"
	"void main() {\n"
	"	fragTexCoord = vertexTexCoord;\n"
	"	fragColor = vertexColor;\n"
	"	fragNormal = vec3(matNormal * vec4(vertexNormal, 0.0));\n"
	"	gl_Position = mvp * vec4(vertexPosition, 1.0);\n"
	"}\n";

static const char *FS =
	"#version 330\n"
	"in vec2 fragTexCoord;\n"
	"in vec3 fragNormal;\n"
	"in vec4 fragColor;\n"
	"uniform sampler2D texture0;\n"
	"uniform vec4 colDiffuse;\n"
	"uniform vec3 sunDir;\n"    /* direction the light travels */
	"uniform vec3 sunColor;\n"
	"uniform vec3 ambient;\n"
	"uniform int flatColor;\n"  /* 1: plain flatTint, no light, texture or material color */
	"uniform vec4 flatTint;\n"
	"out vec4 finalColor;\n"
	"void main() {\n"
	"	vec3 n = fragNormal;\n"
	"	float diff = 0.7;\n"    /* mesh without normals: flat light */
	"	float up = 0.5;\n"
	"	if (dot(n, n) > 1e-6) {\n"
	"		n = normalize(n);\n"
	"		if (!gl_FrontFacing) n = -n;\n"
	"		diff = max(dot(n, -sunDir), 0.0);\n"
	"		up = n.y * 0.5 + 0.5;\n"
	"	}\n"
	"	vec3 amb = ambient * mix(0.6, 1.2, up);\n"  /* sky above, ground below */
	"	vec4 base = texture(texture0, fragTexCoord) * colDiffuse * fragColor;\n"
	"	finalColor = vec4(base.rgb * (amb + sunColor * diff), base.a);\n"
	"	if (flatColor == 1) finalColor = flatTint;\n"
	"}\n";

typedef struct {
	Model model;
	char name[128];
	float scale;
	Vector3 offset;  /* puts the model's base center at the slot's origin */
} ITEM;

static ITEM *items;
static int n_items;
static Shader shader;

static char msg[300];
static double msg_until;

static float yaw = 35.0f, pitch = 25.0f, dist = 8.0f;
static Vector3 target = {0.0f, 1.0f, 0.0f};
static int wireframe;  /* 0 solid, 1 wireframe, 2 green wire only, no texture, faces occlude */

static void set_flat(int on, Color c)
{
	float tint[4] = {c.r / 255.0f, c.g / 255.0f, c.b / 255.0f, c.a / 255.0f};

	SetShaderValue(shader, GetShaderLocation(shader, "flatTint"), tint, SHADER_UNIFORM_VEC4);
	SetShaderValue(shader, GetShaderLocation(shader, "flatColor"), &on, SHADER_UNIFORM_INT);
}

static void say(const char *what, const char *name)
{
	strcpy(msg, what);
	strncat(msg, name, sizeof msg - strlen(msg) - 1);
	msg_until = GetTime() + MSG_SECS;
}

static void set_title(void)
{
	char title[256] = "model3d";

	for (int i = 0; i < n_items && strlen(title) < 200; i++) {
		strcat(title, i ? ", " : " - ");
		strcat(title, items[i].name);
	}
	SetWindowTitle(title);
}

static void frame_camera(void)
{
	float half = n_items * SLOT_WIDTH * 0.5f;

	target = (Vector3){0.0f, FIT_SIZE * 0.5f, 0.0f};
	dist = fmaxf(6.0f, half * 2.2f + 4.0f);
}

/* raylib's OBJ loader fans every polygon and overflows its buffer on faces with
 * more than 5 vertices, so n-gons are ear-clipped here into triangles first */
typedef struct {
	char *p;
	size_t len, cap;
} BUF;

static int buf_add(BUF *b, const char *s, size_t n)
{
	if (b->len + n + 1 > b->cap) {
		size_t cap = b->cap ? b->cap : 4096;

		while (cap < b->len + n + 1)
			cap *= 2;
		char *p = realloc(b->p, cap);
		if (!p)
			return 0;
		b->p = p;
		b->cap = cap;
	}
	memcpy(b->p + b->len, s, n);
	b->len += n;
	b->p[b->len] = 0;
	return 1;
}

static int face_vertex(const char *tok, int nv)
{
	int i = atoi(tok);

	if (i < 0)
		i += nv;
	else
		i -= 1;
	return i >= 0 && i < nv ? i : -1;
}

static int in_triangle(float ax, float ay, float bx, float by, float cx, float cy, float px, float py)
{
	float d1 = (px - bx) * (ay - by) - (ax - bx) * (py - by);
	float d2 = (px - cx) * (by - cy) - (bx - cx) * (py - cy);
	float d3 = (px - ax) * (cy - ay) - (cx - ax) * (py - ay);

	return !(((d1 < 0) || (d2 < 0) || (d3 < 0)) && ((d1 > 0) || (d2 > 0) || (d3 > 0)));
}

/* tri receives 3 * (n - 2) positions into the face's vertex list */
static void ear_clip(const Vector3 *pos, const int *vi, int n, int *tri)
{
	enum { MAXN = 4096 };
	float x[MAXN], y[MAXN];
	int idx[MAXN];
	Vector3 nrm = {0, 0, 0};
	int out = 0;

	if (n > MAXN)
		n = MAXN;
	for (int i = 0; i < n; i++) {
		Vector3 a = pos[vi[i]], b = pos[vi[(i + 1) % n]];

		nrm.x += (a.y - b.y) * (a.z + b.z);
		nrm.y += (a.z - b.z) * (a.x + b.x);
		nrm.z += (a.x - b.x) * (a.y + b.y);
	}
	float ax = fabsf(nrm.x), ay = fabsf(nrm.y), az = fabsf(nrm.z);
	int drop = ax >= ay && ax >= az ? 0 : (ay >= az ? 1 : 2);
	float sign = (drop == 0 ? nrm.x : drop == 1 ? nrm.y : nrm.z) < 0 ? -1.0f : 1.0f;

	for (int i = 0; i < n; i++) {
		Vector3 p = pos[vi[i]];

		/* keep the winding of the original face when projecting */
		if (drop == 0) { x[i] = p.y; y[i] = p.z; }
		else if (drop == 1) { x[i] = p.z; y[i] = p.x; }
		else { x[i] = p.x; y[i] = p.y; }
		idx[i] = i;
	}
	int left = n;

	while (left > 3) {
		int found = -1;

		for (int i = 0; i < left && found < 0; i++) {
			int a = idx[(i + left - 1) % left], b = idx[i], c = idx[(i + 1) % left];
			float cross = (x[b] - x[a]) * (y[c] - y[a]) - (y[b] - y[a]) * (x[c] - x[a]);

			if (cross * sign <= 0)
				continue;  /* reflex or degenerate corner */
			int ok = 1;
			for (int j = 0; j < left && ok; j++) {
				int k = idx[j];

				if (k != a && k != b && k != c && in_triangle(x[a], y[a], x[b], y[b], x[c], y[c], x[k], y[k]))
					ok = 0;
			}
			if (ok)
				found = i;
		}
		if (found < 0)
			found = 0;  /* degenerate polygon: cut anyway so it ends */
		tri[out++] = idx[(found + left - 1) % left];
		tri[out++] = idx[found];
		tri[out++] = idx[(found + 1) % left];
		memmove(idx + found, idx + found + 1, (size_t)(left - found - 1) * sizeof *idx);
		left--;
	}
	tri[out++] = idx[0];
	tri[out++] = idx[1];
	tri[out++] = idx[2];
}

/* returns the triangulated OBJ text, or NULL when no face needs it */
static char *triangulate_obj(const char *text)
{
	BUF o = {0};
	Vector3 *pos = NULL;
	int nv = 0, capv = 0, changed = 0, ok = 1;
	const char *s = text;

	while (*s && ok) {
		const char *e = strchr(s, '\n');
		size_t len = e ? (size_t)(e - s) : strlen(s);
		size_t keep = len;

		if (keep && s[keep - 1] == '\r')
			keep--;
		if (keep > 1 && s[0] == 'v' && (s[1] == ' ' || s[1] == '\t')) {
			if (nv == capv) {
				capv = capv ? capv * 2 : 1024;
				Vector3 *p = realloc(pos, (size_t)capv * sizeof *pos);
				if (!p) { ok = 0; break; }
				pos = p;
			}
			pos[nv] = (Vector3){0, 0, 0};
			sscanf(s + 1, "%f %f %f", &pos[nv].x, &pos[nv].y, &pos[nv].z);
			nv++;
		}
		int done = 0;

		if (keep > 1 && s[0] == 'f' && (s[1] == ' ' || s[1] == '\t')) {
			char *line = malloc(keep + 1);
			char **tok = NULL;
			int *vi = NULL, n = 0, capn = 0;

			if (!line) { ok = 0; break; }
			memcpy(line, s, keep);
			line[keep] = 0;
			for (char *t = strtok(line + 1, " \t"); t; t = strtok(NULL, " \t")) {
				if (n == capn) {
					capn = capn ? capn * 2 : 8;
					char **nt = realloc(tok, (size_t)capn * sizeof *tok);
					int *nvi = realloc(vi, (size_t)capn * sizeof *vi);
					if (nt) tok = nt;
					if (nvi) vi = nvi;
					if (!nt || !nvi) { ok = 0; break; }
				}
				tok[n] = t;
				vi[n] = face_vertex(t, nv);
				n++;
			}
			if (ok && n > 3) {
				int *tri = malloc((size_t)(n < 4096 ? n : 4096) * 3 * sizeof *tri);
				int valid = tri != NULL;

				for (int i = 0; i < n && valid; i++)
					valid = vi[i] >= 0;
				if (valid) {
					ear_clip(pos, vi, n < 4096 ? n : 4096, tri);
					for (int t = 0; t < (n < 4096 ? n : 4096) - 2; t++) {
						buf_add(&o, "f", 1);
						for (int k = 0; k < 3; k++) {
							buf_add(&o, " ", 1);
							buf_add(&o, tok[tri[t * 3 + k]], strlen(tok[tri[t * 3 + k]]));
						}
						buf_add(&o, "\n", 1);
					}
					done = changed = 1;
				}
				free(tri);
			}
			free(line);
			free(tok);
			free(vi);
		}
		if (!done && ok) {
			buf_add(&o, s, keep);
			buf_add(&o, "\n", 1);
		}
		s = e ? e + 1 : s + len;
	}
	free(pos);
	if (!ok || !changed) {
		free(o.p);
		return NULL;
	}
	return o.p;
}

static Model load_model(const char *path)
{
	if (IsFileExtension(path, ".obj")) {
		char *text = LoadFileText(path);
		char *fixed = text ? triangulate_obj(text) : NULL;

		if (text)
			UnloadFileText(text);
		if (fixed) {
			/* next to the original so the mtllib and textures still resolve */
			const char *dir = GetDirectoryPath(path);
			char tmp[1024];

			snprintf(tmp, sizeof tmp, "%s%s.model3d_tmp.obj", dir, dir[0] ? "/" : "");
			if (SaveFileText(tmp, fixed)) {
				Model m = LoadModel(tmp);

				remove(tmp);
				free(fixed);
				return m;
			}
			free(fixed);
		}
	}
	return LoadModel(path);
}

static void add_model(const char *path)
{
	static const char *EXTS = ".obj;.gltf;.glb;.iqm;.vox;.m3d";
	const char *file = GetFileName(path);

	if (!IsFileExtension(path, EXTS)) {
		say("unsupported format: ", file);
		return;
	}
	Model m = load_model(path);
	if (!IsModelValid(m)) {
		say("failed to load: ", file);
		return;
	}
	for (int i = 0; i < m.materialCount; i++)
		m.materials[i].shader = shader;

	BoundingBox bb = GetModelBoundingBox(m);
	Vector3 size = Vector3Subtract(bb.max, bb.min);
	float big = fmaxf(size.x, fmaxf(size.y, size.z));
	float scale = big > 1e-6f ? FIT_SIZE / big : 1.0f;

	ITEM *grown = realloc(items, (size_t)(n_items + 1) * sizeof *items);
	if (!grown) {
		UnloadModel(m);
		say("out of memory: ", file);
		return;
	}
	items = grown;
	ITEM *it = &items[n_items++];
	it->model = m;
	it->scale = scale;
	it->offset = (Vector3){-(bb.min.x + bb.max.x) * 0.5f * scale, -bb.min.y * scale, -(bb.min.z + bb.max.z) * 0.5f * scale};
	strncpy(it->name, file, sizeof it->name - 1);
	it->name[sizeof it->name - 1] = 0;
}

static void camera_input(void)
{
	Vector2 d = GetMouseDelta();

	if (IsMouseButtonDown(MOUSE_BUTTON_LEFT)) {
		yaw -= d.x * 0.3f;
		pitch += d.y * 0.3f;
		pitch = Clamp(pitch, -85.0f, 89.0f);
	}
	if (IsMouseButtonDown(MOUSE_BUTTON_RIGHT) || IsMouseButtonDown(MOUSE_BUTTON_MIDDLE)) {
		float ry = yaw * DEG2RAD;
		Vector3 right = {cosf(ry), 0.0f, -sinf(ry)};
		float k = dist * 0.0015f;

		target = Vector3Add(target, Vector3Scale(right, -d.x * k));
		target.y += d.y * k;
	}
	if (IsMouseButtonPressed(MOUSE_BUTTON_MIDDLE))
		wireframe = (wireframe + 1) % 3;
	float wheel = GetMouseWheelMove();
	if (wheel != 0.0f)
		dist = Clamp(dist * powf(0.9f, wheel), 0.5f, 200.0f);
}

static Camera3D make_camera(void)
{
	float ry = yaw * DEG2RAD, rp = pitch * DEG2RAD;
	Vector3 eye = {
		target.x + dist * cosf(rp) * sinf(ry),
		target.y + dist * sinf(rp),
		target.z + dist * cosf(rp) * cosf(ry),
	};
	return (Camera3D){eye, target, {0.0f, 1.0f, 0.0f}, 45.0f, CAMERA_PERSPECTIVE};
}

static void set_vec3(const char *name, Vector3 v)
{
	SetShaderValue(shader, GetShaderLocation(shader, name), &v, SHADER_UNIFORM_VEC3);
}

static void load_dropped(void)
{
	FilePathList files = LoadDroppedFiles();
	int before = n_items;

	for (unsigned i = 0; i < files.count; i++)
		add_model(files.paths[i]);
	UnloadDroppedFiles(files);
	if (n_items != before) {
		frame_camera();
		set_title();
	}
}

int main(void)
{
	int argc = 0;
	wchar_t **wargv = CommandLineToArgvW(GetCommandLineW(), &argc);

	SetTraceLogLevel(LOG_NONE);
	SetConfigFlags(FLAG_MSAA_4X_HINT | FLAG_VSYNC_HINT | FLAG_WINDOW_RESIZABLE);
	InitWindow(1100, 700, "model3d");
	SetWindowMinSize(320, 240);
	rlDisableBackfaceCulling();

	shader = LoadShaderFromMemory(VS, FS);
	set_vec3("sunDir", Vector3Normalize((Vector3){-0.5f, -1.0f, -0.35f}));
	set_vec3("sunColor", (Vector3){0.8f, 0.75f, 0.65f});
	set_vec3("ambient", (Vector3){0.26f, 0.30f, 0.38f});

	int before = n_items;
	for (int i = 1; wargv && i < argc; i++) {
		char path[1024];

		if (WideCharToMultiByte(65001, 0, wargv[i], -1, path, sizeof path, NULL, NULL) > 0)
			add_model(path);
	}
	if (wargv)
		LocalFree(wargv);
	if (n_items != before) {
		frame_camera();
		set_title();
	}

	while (!WindowShouldClose()) {
		if (IsFileDropped())
			load_dropped();
		camera_input();

		BeginDrawing();
		ClearBackground((Color){38, 38, 43, 255});

		BeginMode3D(make_camera());
		float half = fmaxf(10.0f, n_items * SLOT_WIDTH * 0.5f + 4.0f);
		DrawGrid((int)ceilf(half) * 2, 1.0f);
		for (int pass = 0; pass < (wireframe == 2 ? 2 : 1); pass++) {
			int overlay = pass == 1;
				int hidden = wireframe == 2 && pass == 0;  /* background-colored fill: only hides what is behind faces */

			if (wireframe == 1 || overlay)
				rlEnableWireMode();
			if (hidden) {
				glEnable(GL_POLYGON_OFFSET_FILL);  /* pushes the fill back so the wire on the faces passes the depth test */
				glPolygonOffset(2.0f, 2.0f);
			}
			set_flat(overlay || hidden, overlay ? (Color){0x00, 0xff, 0x00, 0xff} : (Color){38, 38, 43, 255});
			for (int i = 0; i < n_items; i++) {
				ITEM *it = &items[i];
				Vector3 pos = it->offset;
				float s = it->scale;

				pos.x += ((float)i - (n_items - 1) * 0.5f) * SLOT_WIDTH;
				DrawModelEx(it->model, pos, (Vector3){0.0f, 1.0f, 0.0f}, 0.0f,
				            (Vector3){s, s, s}, overlay ? (Color){0x00, 0xff, 0x00, 0xff} : hidden ? (Color){38, 38, 43, 255} : WHITE);
			}
			if (hidden)
				glDisable(GL_POLYGON_OFFSET_FILL);
			if (wireframe == 1 || overlay)
				rlDisableWireMode();
		}
		set_flat(0, WHITE);
		EndMode3D();

		if (!n_items) {
			const char *hint = "Drop 3D files here (obj, gltf, glb, iqm, vox, m3d)";
			DrawText(hint, (GetScreenWidth() - MeasureText(hint, 20)) / 2, GetScreenHeight() / 2 - 10, 20, GRAY);
		}
		if (n_items) {
			long tris = 0;

			for (int i = 0; i < n_items; i++)
				for (int m = 0; m < items[i].model.meshCount; m++)
					tris += items[i].model.meshes[m].triangleCount;
			DrawText(TextFormat("Triangles: %ld", tris), 12, GetScreenHeight() - 40, 27, LIGHTGRAY);
		}
		if (GetTime() < msg_until)
			DrawText(msg, 12, GetScreenHeight() - 76, 27, (Color){230, 120, 110, 255});
		EndDrawing();
	}

	for (int i = 0; i < n_items; i++)
		UnloadModel(items[i].model);
	free(items);
	UnloadShader(shader);
	CloseWindow();
	return 0;
}
