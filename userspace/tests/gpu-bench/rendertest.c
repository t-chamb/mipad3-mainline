/*
 * rendertest: draws a fixed set of scenes off screen and writes what came out, so that two
 * drivers (or two builds of one) can be compared pixel for pixel.
 *
 * The scenes go after what a tile-based renderer with hidden surface removal can get wrong:
 * draw order among opaque, blended and discarding draws, depth and stencil, colour masks,
 * partly covered pixels, derivatives at triangle edges, multisampling and sample masks.
 *
 * rendertest OUTDIR [DEVICE]
 *   DEVICE  a DRM render node (GBM platform); without it the surfaceless platform is used.
 *
 * Writes OUTDIR/<scene>.rgba (raw RGBA8, SIZE x SIZE, bottom row first) and prints one line
 * per scene: name, "exact" or "impl", and a checksum. "exact" scenes are built so that
 * every conformant implementation gives the same bytes (flat colours whose components are
 * n/255, sums that stay exact, no filtering); "impl" scenes may differ between
 * implementations (sample positions, line rules, level-of-detail), but not between two
 * builds of the same driver.
 */
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl31.h>
#include <GLES2/gl2ext.h>
#ifdef HAVE_GBM
#include <gbm.h>
#endif

#define SIZE 256

static const char *outdir;
static EGLDisplay dpy;
static int gl_minor;

static void die(const char *what)
{
	fprintf(stderr, "rendertest: %s (EGL 0x%x, GL 0x%x)\n", what, eglGetError(), glGetError());
	exit(1);
}

/* A small fixed generator: the scenes must be the same on every run and every machine. */
static uint32_t rng_state;
static uint32_t rnd(void)
{
	rng_state = rng_state * 1664525u + 1013904223u;
	return rng_state >> 8;
}
/* A window coordinate in 1/8 pixels, kept off pixel centres and pixel edges. */
static int rnd_sub(void)
{
	int sub = (int)(rnd() % (SIZE * 8 + 64 * 8)) - 32 * 8; /* a little past the edges too */
	if ((sub & 7) == 0 || (sub & 7) == 4)
		sub += 1;
	return sub;
}
/* The same in clip space; exact, the sizes being powers of two. */
static float to_clip(int sub)
{
	return (float)sub / (SIZE * 4.0f) - 1.0f;
}
static float rnd_coord(void)
{
	return to_clip(rnd_sub());
}
/* Whether the line through two points passes exactly through a pixel centre between them.
 * Which side such a pixel falls on is a tie; real rasterizers break it differently, so
 * the scenes stay away from it. */
static int edge_hits_centre(int ax, int ay, int bx, int by)
{
	int x0 = (ax < bx ? ax : bx) / 8 - 1, x1 = (ax > bx ? ax : bx) / 8 + 1;
	int y0 = (ay < by ? ay : by) / 8 - 1, y1 = (ay > by ? ay : by) / 8 + 1;

	for (int j = y0 < 0 ? 0 : y0; j <= y1 && j < SIZE; j++)
		for (int i = x0 < 0 ? 0 : x0; i <= x1 && i < SIZE; i++)
			if ((long long)(bx - ax) * (8 * j + 4 - ay) == (long long)(by - ay) * (8 * i + 4 - ax))
				return 1;
	return 0;
}
/* A colour component that survives the trip through an 8-bit channel unchanged. */
static float rnd_comp(void)
{
	return (float)(rnd() % 256) / 255.0f;
}

static GLuint compile(GLenum type, const char *src)
{
	GLuint s = glCreateShader(type);
	GLint ok;

	glShaderSource(s, 1, &src, NULL);
	glCompileShader(s);
	glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
	if (!ok) {
		char log[1024];
		glGetShaderInfoLog(s, sizeof(log), NULL, log);
		fprintf(stderr, "%s\n%s\n", src, log);
		die("shader");
	}
	return s;
}

static GLuint link_program(const char *vs, const char *fs)
{
	GLuint prog = glCreateProgram();
	GLint ok;

	glAttachShader(prog, compile(GL_VERTEX_SHADER, vs));
	glAttachShader(prog, compile(GL_FRAGMENT_SHADER, fs));
	glBindAttribLocation(prog, 0, "p");
	glLinkProgram(prog);
	glGetProgramiv(prog, GL_LINK_STATUS, &ok);
	if (!ok) {
		char log[1024];
		glGetProgramInfoLog(prog, sizeof(log), NULL, log);
		fprintf(stderr, "%s\n%s\n", fs, log);
		die("link");
	}
	return prog;
}

#define VS_BODY \
	"in vec3 p; uniform float z; out vec2 t;\n" \
	"void main() { t = p.xy * 0.5 + 0.5; gl_Position = vec4(p.xy, z, 1.0); gl_PointSize = 9.0; }\n"
static const char *VS = "#version 300 es\n" VS_BODY;
static const char *VS_310 = "#version 310 es\n" VS_BODY;

/* One colour for the whole primitive. */
static const char *FS_FLAT =
	"#version 300 es\nprecision highp float;\n"
	"uniform vec4 c; out vec4 o;\n"
	"void main() { o = c; }\n";
/* The same, with every other 4x4 block discarded. */
static const char *FS_DISCARD =
	"#version 300 es\nprecision highp float;\n"
	"uniform vec4 c; out vec4 o;\n"
	"void main() { ivec2 q = ivec2(gl_FragCoord.xy) / 4; if (((q.x + q.y) & 1) == 1) discard; o = c; }\n";
/* Two colour attachments. */
static const char *FS_MRT =
	"#version 300 es\nprecision highp float;\n"
	"uniform vec4 c; layout(location = 0) out vec4 o0; layout(location = 1) out vec4 o1;\n"
	"void main() { o0 = c; o1 = c.gbra; }\n";
/* A texture, as it is. */
static const char *FS_TEX =
	"#version 300 es\nprecision highp float;\n"
	"uniform sampler2D s; in vec2 t; out vec4 o;\n"
	"void main() { o = texture(s, t); }\n";
/* A texture with the coordinates squeezed, so that the level of detail comes into it. */
static const char *FS_TEX_LOD =
	"#version 300 es\nprecision highp float;\n"
	"uniform sampler2D s; uniform vec4 c; in vec2 t; out vec4 o;\n"
	"void main() { o = texture(s, t * c.xy * 8.0 + t.yx * t.yx * c.z * 4.0); }\n";
/* Screen-space derivatives of something that is not linear, so every pixel matters. */
static const char *FS_DERIV =
	"#version 300 es\nprecision highp float;\n"
	"uniform vec4 c; in vec2 t; out vec4 o;\n"
	"void main() { float v = t.x * t.y * 97.0 + t.x * t.x * 31.0;\n"
	"  o = vec4(fract(abs(dFdx(v)) * 4.0), fract(abs(dFdy(v)) * 4.0), c.b, 1.0); }\n";
/* Early depth and stencil tests asked for by the shader, without and with a discard. */
static const char *FS_EARLY =
	"#version 310 es\nprecision highp float;\n"
	"layout(early_fragment_tests) in;\n"
	"uniform vec4 c; out vec4 o;\n"
	"void main() { o = c; }\n";
static const char *FS_EARLY_DISCARD =
	"#version 310 es\nprecision highp float;\n"
	"layout(early_fragment_tests) in;\n"
	"uniform vec4 c; out vec4 o;\n"
	"void main() { ivec2 q = ivec2(gl_FragCoord.xy) / 4; if (((q.x + q.y) & 1) == 1) discard; o = c; }\n";
/* The shader's own sample mask. */
static const char *FS_SAMPLE_MASK =
	"#version 310 es\n#extension GL_OES_sample_variables : require\nprecision highp float;\n"
	"uniform vec4 c; out vec4 o;\n"
	"void main() { ivec2 q = ivec2(gl_FragCoord.xy) / 4; gl_SampleMask[0] = ((q.x + q.y) & 1) == 1 ? 0 : (((q.x & 1) == 1) ? 5 : 15); o = c; }\n";

/* Writes to memory besides the colour: one word per pixel and draw in a storage buffer,
 * without and with early tests. Plain stores, so that a missing word can only mean the
 * shader did not run there. */
#define FS_MEMORY_BODY \
	"layout(std430, binding = 0) buffer B { uint d[]; };\n" \
	"uniform vec4 c; uniform int slot; out vec4 o;\n" \
	"void main() { ivec2 q = ivec2(gl_FragCoord.xy); d[slot * 65536 + q.y * 256 + q.x] = 1u; o = c; }\n"
static const char *FS_MEMORY =
	"#version 310 es\nprecision highp float; precision highp int;\n" FS_MEMORY_BODY;
static const char *FS_MEMORY_EARLY =
	"#version 310 es\nprecision highp float; precision highp int;\n"
	"layout(early_fragment_tests) in;\n" FS_MEMORY_BODY;

static GLuint prog_flat, prog_discard, prog_mrt, prog_tex, prog_tex_lod, prog_deriv, prog_early,
	prog_early_discard, prog_sample_mask, prog_memory, prog_memory_early;
static GLuint vbo;

static void use(GLuint prog, float r, float g, float b, float a, float z)
{
	glUseProgram(prog);
	glUniform4f(glGetUniformLocation(prog, "c"), r, g, b, a);
	glUniform1f(glGetUniformLocation(prog, "z"), z);
}

/* The same with a random colour. The order in which a call's arguments are evaluated is the
 * compiler's choice, so random values are always drawn one statement at a time. */
static void use_rnd(GLuint prog, float a, float z)
{
	float r = rnd_comp();
	float g = rnd_comp();
	float b = rnd_comp();

	use(prog, r, g, b, a, z);
}

static void draw(GLenum mode, const float *xy, int count)
{
	glBindBuffer(GL_ARRAY_BUFFER, vbo);
	glBufferData(GL_ARRAY_BUFFER, count * 2 * sizeof(float), xy, GL_STREAM_DRAW);
	glEnableVertexAttribArray(0);
	glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, NULL);
	glDrawArrays(mode, 0, count);
}

static void full_quad(void)
{
	static const float xy[] = { -1, -1, 1, -1, -1, 1, 1, 1 };
	draw(GL_TRIANGLE_STRIP, xy, 4);
}

static void rect(float x0, float y0, float x1, float y1)
{
	const float xy[] = { x0, y0, x1, y0, x0, y1, x1, y1 };
	draw(GL_TRIANGLE_STRIP, xy, 4);
}

/* "exact" scenes take their triangles from a family that keeps every edge at least a
 * quarter of a pixel away from every pixel centre: half of an axis-aligned square, cut along
 * a diagonal. Any other triangle comes within a hair of some pixel centre somewhere, and
 * rasterizers differ in how exactly they compute (llvmpipe and a hardware GPU disagree on
 * about one pixel per scene of free triangles). */
static int safe_geometry;

static void rnd_triangle(void)
{
	int sub[6];
	float xy[6];

	if (safe_geometry) {
		int n = (1 + (int)(rnd() % 150)) * 8, anti = rnd() & 1, corner = rnd() & 1;
		int x0 = ((int)(rnd() % (SIZE + 40)) - 100) * 8 + 2;
		int y0 = ((int)(rnd() % (SIZE + 40)) - 100) * 8 + (anti ? 2 : 6);

		if (anti) { /* cut from (x0, y0 + n) to (x0 + n, y0): x + y is a half pixel off the centres */
			sub[0] = x0; sub[1] = y0 + n; sub[2] = x0 + n; sub[3] = y0;
			sub[4] = corner ? x0 : x0 + n; sub[5] = corner ? y0 : y0 + n;
		} else { /* cut from (x0, y0) to (x0 + n, y0 + n): x - y is a half pixel off the centres */
			sub[0] = x0; sub[1] = y0; sub[2] = x0 + n; sub[3] = y0 + n;
			sub[4] = corner ? x0 + n : x0; sub[5] = corner ? y0 : y0 + n;
		}
		if (rnd() & 1) { /* both windings */
			int t;
			t = sub[0]; sub[0] = sub[2]; sub[2] = t;
			t = sub[1]; sub[1] = sub[3]; sub[3] = t;
		}
		for (int i = 0; i < 6; i++)
			xy[i] = to_clip(sub[i]);
		draw(GL_TRIANGLES, xy, 3);
		return;
	}

	do {
		for (int i = 0; i < 6; i++)
			sub[i] = rnd_sub();
	} while (edge_hits_centre(sub[0], sub[1], sub[2], sub[3]) || edge_hits_centre(sub[2], sub[3], sub[4], sub[5]) ||
		 edge_hits_centre(sub[4], sub[5], sub[0], sub[1]));
	for (int i = 0; i < 6; i++)
		xy[i] = to_clip(sub[i]);
	draw(GL_TRIANGLES, xy, 3);
}

/* A depth value that is exactly representable in 16 and 24 bits alike, one per layer. */
static float layer_z(int layer)
{
	return (float)layer / 64.0f * 2.0f - 1.0f; /* clip z; window z = layer/64 */
}

/* ---- render targets ---- */

struct target {
	GLuint fbo, color[2], depth;
	GLuint resolve_fbo, resolve_color; /* multisampled targets resolve into these */
	int samples;
};

static void target_make(struct target *t, GLenum color_format, int ncolor, int depth_stencil,
			int samples)
{
	memset(t, 0, sizeof(*t));
	t->samples = samples;
	glGenFramebuffers(1, &t->fbo);
	glBindFramebuffer(GL_FRAMEBUFFER, t->fbo);
	for (int i = 0; i < ncolor; i++) {
		if (samples) {
			glGenRenderbuffers(1, &t->color[i]);
			glBindRenderbuffer(GL_RENDERBUFFER, t->color[i]);
			glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, color_format, SIZE, SIZE);
			glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0 + i, GL_RENDERBUFFER,
						  t->color[i]);
		} else {
			glGenTextures(1, &t->color[i]);
			glBindTexture(GL_TEXTURE_2D, t->color[i]);
			glTexStorage2D(GL_TEXTURE_2D, 1, color_format, SIZE, SIZE);
			glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0 + i, GL_TEXTURE_2D,
					       t->color[i], 0);
		}
	}
	if (depth_stencil) {
		glGenRenderbuffers(1, &t->depth);
		glBindRenderbuffer(GL_RENDERBUFFER, t->depth);
		if (samples)
			glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, GL_DEPTH24_STENCIL8, SIZE, SIZE);
		else
			glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, SIZE, SIZE);
		glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, t->depth);
	}
	if (ncolor == 2) {
		const GLenum bufs[] = { GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1 };
		glDrawBuffers(2, bufs);
	}
	if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
		die("framebuffer incomplete");
	if (samples) {
		glGenFramebuffers(1, &t->resolve_fbo);
		glBindFramebuffer(GL_FRAMEBUFFER, t->resolve_fbo);
		glGenTextures(1, &t->resolve_color);
		glBindTexture(GL_TEXTURE_2D, t->resolve_color);
		glTexStorage2D(GL_TEXTURE_2D, 1, color_format, SIZE, SIZE);
		glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t->resolve_color, 0);
		glBindFramebuffer(GL_FRAMEBUFFER, t->fbo);
	}
	glViewport(0, 0, SIZE, SIZE);
}

static void target_free(struct target *t)
{
	glBindFramebuffer(GL_FRAMEBUFFER, 0);
	glDeleteFramebuffers(1, &t->fbo);
	if (t->samples) {
		glDeleteRenderbuffers(2, t->color);
		glDeleteFramebuffers(1, &t->resolve_fbo);
		glDeleteTextures(1, &t->resolve_color);
	} else {
		glDeleteTextures(2, t->color);
	}
	glDeleteRenderbuffers(1, &t->depth);
}

/* Records SIZE x SIZE RGBA8 pixels under `name`. */
static void save_pixels(const uint8_t *px, const char *name, int exact)
{
	char path[512];
	uint32_t sum = 2166136261u;
	FILE *f;

	for (size_t i = 0; i < SIZE * SIZE * 4; i++)
		sum = (sum ^ px[i]) * 16777619u;
	snprintf(path, sizeof(path), "%s/%s.rgba", outdir, name);
	f = fopen(path, "wb");
	if (!f || fwrite(px, 1, SIZE * SIZE * 4, f) != SIZE * SIZE * 4)
		die("write");
	fclose(f);
	printf("%-34s %-5s %08x\n", name, exact ? "exact" : "impl", sum);
	fflush(stdout);
}

/* Reads colour attachment `index` back and records it under `name`. */
static void target_save(struct target *t, int index, const char *name, int exact)
{
	static uint8_t px[SIZE * SIZE * 4];

	if (t->samples) {
		glBindFramebuffer(GL_READ_FRAMEBUFFER, t->fbo);
		glBindFramebuffer(GL_DRAW_FRAMEBUFFER, t->resolve_fbo);
		glBlitFramebuffer(0, 0, SIZE, SIZE, 0, 0, SIZE, SIZE, GL_COLOR_BUFFER_BIT, GL_NEAREST);
		glBindFramebuffer(GL_FRAMEBUFFER, t->resolve_fbo);
	} else {
		glBindFramebuffer(GL_FRAMEBUFFER, t->fbo);
		glReadBuffer(GL_COLOR_ATTACHMENT0 + index);
	}
	memset(px, 0x5a, sizeof(px));
	glPixelStorei(GL_PACK_ALIGNMENT, 1);
	glReadPixels(0, 0, SIZE, SIZE, GL_RGBA, GL_UNSIGNED_BYTE, px);
	if (glGetError() != GL_NO_ERROR)
		die(name);
	save_pixels(px, name, exact);
	glBindFramebuffer(GL_FRAMEBUFFER, t->fbo);
}

static void reset_state(void)
{
	safe_geometry = 1;
	glDisable(GL_BLEND);
	glDisable(GL_DEPTH_TEST);
	glDisable(GL_STENCIL_TEST);
	glDisable(GL_SCISSOR_TEST);
	glDisable(GL_SAMPLE_COVERAGE);
	glDisable(GL_SAMPLE_ALPHA_TO_COVERAGE);
	glDisable(GL_SAMPLE_MASK);
	glDepthMask(GL_TRUE);
	glDepthFunc(GL_LESS);
	glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
	glStencilMask(0xff);
	glClearColor(16 / 255.0f, 32 / 255.0f, 48 / 255.0f, 1.0f);
	glClearDepthf(1.0f);
	glClearStencil(0);
	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
}

/* ---- the kinds of draw that get mixed ---- */

enum kind { OPAQUE, ADDITIVE, ALPHA_BINARY, DISCARD, MASK_PARTIAL, MASK_NONE, KINDS };

static void set_kind(enum kind k, float z)
{
	float r = rnd_comp();
	float g = rnd_comp();
	float b = rnd_comp();
	int bit0, bit1;

	glDisable(GL_BLEND);
	glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
	switch (k) {
	case OPAQUE:
		use(prog_flat, r, g, b, 1.0f, z);
		break;
	case ADDITIVE: /* small addends: the sums are exact until they saturate, and then still exact */
		glEnable(GL_BLEND);
		glBlendFunc(GL_ONE, GL_ONE);
		r = (float)(rnd() % 40) / 255.0f;
		g = (float)(rnd() % 40) / 255.0f;
		b = (float)(rnd() % 40) / 255.0f;
		use(prog_flat, r, g, b, 0.0f, z);
		break;
	case ALPHA_BINARY:
		glEnable(GL_BLEND);
		glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		bit0 = rnd() & 1;
		use(prog_flat, r, g, b, bit0 ? 1.0f : 0.0f, z);
		break;
	case DISCARD:
		use(prog_discard, r, g, b, 1.0f, z);
		break;
	case MASK_PARTIAL:
		bit0 = rnd() & 1;
		bit1 = rnd() & 1;
		glColorMask(bit0, GL_FALSE, GL_TRUE, bit1);
		use(prog_flat, r, g, b, 1.0f, z);
		break;
	case MASK_NONE:
		glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
		use(prog_flat, r, g, b, 1.0f, z);
		break;
	default:
		break;
	}
}

/* ---- scenes ---- */

/* Many overlapping opaque triangles: the last one drawn has to win at every pixel. */
static void scene_opaque_overlap(const char *name, GLenum format, int samples, int exact)
{
	struct target t;

	target_make(&t, format, 1, 0, samples);
	reset_state();
	safe_geometry = exact;
	rng_state = 1;
	for (int i = 0; i < 48; i++) {
		set_kind(OPAQUE, 0.0f);
		rnd_triangle();
	}
	target_save(&t, 0, name, exact);
	target_free(&t);
}

/* Full-screen opaque layers one over the other, what a compositor does. */
static void scene_opaque_layers(void)
{
	struct target t;

	target_make(&t, GL_RGBA8, 1, 0, 0);
	reset_state();
	rng_state = 2;
	for (int i = 0; i < 12; i++) {
		set_kind(OPAQUE, 0.0f);
		if (i < 8)
			full_quad();
		else {
			float x0 = rnd_coord();
			float y0 = rnd_coord();
			float x1 = rnd_coord();
			float y1 = rnd_coord();

			rect(x0, y0, x1, y1);
		}
	}
	target_save(&t, 0, "opaque_layers", 1);
	target_free(&t);
}

/* Opaque triangles with the depth test: the nearest wins whatever the order. */
/* With GL_ALWAYS this one comes out wrong through zink on any Vulkan driver (seen with Mesa
 * 26.2.4 and 26.3.1, lavapipe included): zink turns "always" into "less or equal" for a
 * depth buffer cleared to 1.0 and keeps that for later draws that share the vertex buffer
 * binding and the shaders, so a triangle behind an earlier one loses. Two full-screen quads
 * are enough to show it: the nearer one first, then the farther one. */
static void scene_opaque_depth(const char *name, GLenum func, int reversed_clear)
{
	struct target t;

	target_make(&t, GL_RGBA8, 1, 1, 0);
	reset_state();
	if (reversed_clear) {
		glClearDepthf(0.0f);
		glClear(GL_DEPTH_BUFFER_BIT);
	}
	glEnable(GL_DEPTH_TEST);
	glDepthFunc(func);
	rng_state = 3;
	for (int i = 0; i < 48; i++) {
		set_kind(OPAQUE, layer_z(1 + rnd() % 62));
		rnd_triangle();
	}
	target_save(&t, 0, name, 1);
	target_free(&t);
}

/* Opaque triangles that test depth but mostly do not write it: among those that pass at a
 * pixel, the last one drawn wins, not the nearest. */
static void scene_opaque_depth_nowrite(void)
{
	struct target t;

	target_make(&t, GL_RGBA8, 1, 1, 0);
	reset_state();
	glEnable(GL_DEPTH_TEST);
	rng_state = 4;
	for (int i = 0; i < 72; i++) {
		set_kind(OPAQUE, layer_z(1 + rnd() % 62));
		glDepthMask(i % 3 == 0 ? GL_TRUE : GL_FALSE);
		glDepthFunc(i % 4 == 1 ? GL_LEQUAL : GL_LESS);
		rnd_triangle();
	}
	target_save(&t, 0, "opaque_depth_nowrite", 1);
	target_free(&t);
}

/* Every kind of draw mixed, without and with depth: the order has to hold across kinds. */
static void scene_mixed(const char *name, int depth, int samples, int exact, uint32_t seed, int count)
{
	struct target t;

	target_make(&t, GL_RGBA8, 1, depth, samples);
	reset_state();
	if (depth)
		glEnable(GL_DEPTH_TEST);
	safe_geometry = exact;
	rng_state = seed;
	for (int i = 0; i < count; i++) {
		enum kind k = rnd() % KINDS;
		float z = depth ? layer_z(1 + rnd() % 62) : 0.0f;

		if (depth)
			glDepthMask(k == ADDITIVE || k == ALPHA_BINARY ? GL_FALSE : GL_TRUE);
		set_kind(k, z);
		if (rnd() % 5 == 0)
			full_quad();
		else
			rnd_triangle();
	}
	target_save(&t, 0, name, exact);
	target_free(&t);
}

/* A discarding draw must not write depth where it discards. */
static void scene_discard_depth(void)
{
	struct target t;

	target_make(&t, GL_RGBA8, 1, 1, 0);
	reset_state();
	glEnable(GL_DEPTH_TEST);
	use(prog_discard, 200 / 255.0f, 10 / 255.0f, 10 / 255.0f, 1.0f, layer_z(10));
	full_quad();
	use(prog_flat, 10 / 255.0f, 200 / 255.0f, 10 / 255.0f, 1.0f, layer_z(30));
	full_quad();
	use(prog_flat, 10 / 255.0f, 10 / 255.0f, 200 / 255.0f, 1.0f, layer_z(20));
	rect(-0.5f, -0.5f, 0.5f, 0.5f);
	target_save(&t, 0, "discard_depth", 1);
	target_free(&t);
}

/* Depth laid down with colour writes off, then colour drawn where depth is equal. */
static void scene_depth_prepass(void)
{
	struct target t;

	target_make(&t, GL_RGBA8, 1, 1, 0);
	reset_state();
	glEnable(GL_DEPTH_TEST);
	for (int pass = 0; pass < 2; pass++) {
		rng_state = 5;
		glDepthFunc(pass ? GL_EQUAL : GL_LESS);
		glDepthMask(pass ? GL_FALSE : GL_TRUE);
		for (int i = 0; i < 32; i++) {
			float z = layer_z(1 + rnd() % 62);

			set_kind(OPAQUE, z);
			if (!pass)
				glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
			rnd_triangle();
		}
	}
	target_save(&t, 0, "depth_prepass", 1);
	target_free(&t);
}

/* A stencil mask written with colour off, then opaque draws limited to it. */
static void scene_stencil(void)
{
	struct target t;

	target_make(&t, GL_RGBA8, 1, 1, 0);
	reset_state();
	rng_state = 6;
	glEnable(GL_STENCIL_TEST);
	glStencilFunc(GL_ALWAYS, 1, 0xff);
	glStencilOp(GL_KEEP, GL_KEEP, GL_INCR);
	for (int i = 0; i < 10; i++) {
		set_kind(i & 1 ? DISCARD : MASK_NONE, 0.0f);
		if (i & 1)
			glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
		rnd_triangle();
	}
	glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
	for (int ref = 0; ref < 4; ref++) {
		glStencilFunc(GL_EQUAL, ref, 0xff);
		use(prog_flat, ref * 80 / 255.0f, 255 / 255.0f - ref * 60 / 255.0f, 40 / 255.0f, 1.0f, 0.0f);
		glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
		full_quad();
	}
	target_save(&t, 0, "stencil", 1);
	target_free(&t);
}

/* Scissored clears and draws. */
static void scene_scissor(void)
{
	struct target t;

	target_make(&t, GL_RGBA8, 1, 0, 0);
	reset_state();
	rng_state = 7;
	glEnable(GL_SCISSOR_TEST);
	for (int i = 0; i < 16; i++) {
		int x = rnd() % SIZE;
		int y = rnd() % SIZE;
		int w = 1 + rnd() % 120;
		int h = 1 + rnd() % 120;

		glScissor(x, y, w, h);
		if (i % 3 == 0) {
			float r = rnd_comp();
			float g = rnd_comp();
			float b = rnd_comp();

			glClearColor(r, g, b, 1.0f);
			glClear(GL_COLOR_BUFFER_BIT);
		} else {
			set_kind(i % 3 == 1 ? OPAQUE : DISCARD, 0.0f);
			full_quad();
		}
	}
	target_save(&t, 0, "scissor", 1);
	target_free(&t);
}

/* Opaque draws, a read-back in the middle of the frame, more opaque draws. */
static void scene_midframe_read(void)
{
	struct target t;
	uint8_t px[4];

	target_make(&t, GL_RGBA8, 1, 0, 0);
	reset_state();
	rng_state = 8;
	for (int i = 0; i < 30; i++) {
		set_kind(i % 4 == 3 ? ADDITIVE : OPAQUE, 0.0f);
		rnd_triangle();
		if (i % 10 == 9)
			glReadPixels(SIZE / 2, SIZE / 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
	}
	target_save(&t, 0, "midframe_read", 1);
	target_free(&t);
}

/* Two colour attachments, opaque and mixed. */
static void scene_mrt(void)
{
	struct target t;

	target_make(&t, GL_RGBA8, 2, 0, 0);
	reset_state();
	glClearBufferfv(GL_COLOR, 1, (const float[]){ 48 / 255.0f, 16 / 255.0f, 32 / 255.0f, 1.0f });
	rng_state = 9;
	for (int i = 0; i < 40; i++) {
		float r = rnd_comp();
		float g = rnd_comp();
		float b = rnd_comp();

		glDisable(GL_BLEND);
		glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
		if (i % 5 == 3) {
			glEnable(GL_BLEND);
			glBlendFunc(GL_ONE, GL_ONE);
			r = g = b = 20 / 255.0f;
		} else if (i % 5 == 4) {
			glColorMask(GL_TRUE, GL_FALSE, GL_FALSE, GL_TRUE);
		}
		use(prog_mrt, r, g, b, 1.0f, 0.0f);
		rnd_triangle();
	}
	target_save(&t, 0, "mrt_attachment0", 1);
	target_save(&t, 1, "mrt_attachment1", 1);
	target_free(&t);
}

static GLuint make_texture(int mipmapped)
{
	GLuint tex;
	static uint8_t px[64 * 64 * 4];
	int levels = mipmapped ? 7 : 1;

	glGenTextures(1, &tex);
	glBindTexture(GL_TEXTURE_2D, tex);
	glTexStorage2D(GL_TEXTURE_2D, levels, GL_RGBA8, 64, 64);
	rng_state = 77;
	for (int level = 0; level < levels; level++) {
		int size = 64 >> level;

		for (int i = 0; i < size * size; i++) {
			if (mipmapped) { /* one colour per level, with a little pattern */
				px[i * 4 + 0] = 30 + level * 35;
				px[i * 4 + 1] = (i & 1) ? 255 : 0;
				px[i * 4 + 2] = 255 - level * 35;
			} else {
				px[i * 4 + 0] = rnd();
				px[i * 4 + 1] = rnd();
				px[i * 4 + 2] = rnd();
			}
			px[i * 4 + 3] = 255;
		}
		glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
		glTexSubImage2D(GL_TEXTURE_2D, level, 0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, px);
	}
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, mipmapped ? GL_NEAREST_MIPMAP_NEAREST : GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	return tex;
}

/* An opaque textured layer over opaque layers, texels never on a pixel centre. */
static void scene_texture(void)
{
	struct target t;
	GLuint tex = make_texture(0);

	target_make(&t, GL_RGBA8, 1, 0, 0);
	reset_state();
	rng_state = 10;
	set_kind(OPAQUE, 0.0f);
	full_quad();
	glBindTexture(GL_TEXTURE_2D, tex);
	use(prog_tex, 0, 0, 0, 0, 0.0f);
	full_quad();
	set_kind(OPAQUE, 0.0f);
	rnd_triangle();
	target_save(&t, 0, "texture_nearest", 1);
	target_free(&t);
	glDeleteTextures(1, &tex);
}

/* Level of detail and derivatives on many small triangles: every edge pixel needs its
 * neighbours computed, covered or not. */
static void scene_derivatives(const char *name, GLuint prog, int samples)
{
	struct target t;
	GLuint tex = make_texture(1);

	target_make(&t, GL_RGBA8, 1, 0, samples);
	reset_state();
	rng_state = 11;
	glBindTexture(GL_TEXTURE_2D, tex);
	for (int i = 0; i < 160; i++) {
		float cx = rnd_coord();
		float cy = rnd_coord();
		float xy[6];

		for (int v = 0; v < 3; v++) {
			xy[v * 2] = cx + (float)((int)(rnd() % 200) - 100) / 800.0f;
			xy[v * 2 + 1] = cy + (float)((int)(rnd() % 200) - 100) / 800.0f;
		}
		use_rnd(prog, 1.0f, 0.0f);
		draw(GL_TRIANGLES, xy, 3);
	}
	target_save(&t, 0, name, 0);
	target_free(&t);
	glDeleteTextures(1, &tex);
}

/* Points and lines are their own object types in the hardware. */
static void scene_points_lines(void)
{
	struct target t;
	float xy[64];

	target_make(&t, GL_RGBA8, 1, 0, 0);
	reset_state();
	rng_state = 12;
	for (int i = 0; i < 12; i++) {
		for (int v = 0; v < 64; v++)
			xy[v] = rnd_coord();
		set_kind(i % 4 == 3 ? DISCARD : OPAQUE, 0.0f);
		draw(i % 3 == 0 ? GL_POINTS : i % 3 == 1 ? GL_LINES : GL_TRIANGLES, xy, i % 3 == 2 ? 6 : 32);
	}
	target_save(&t, 0, "points_lines", 0);
	target_free(&t);
}

/* Sample coverage, alpha to coverage and the sample mask, on one sample and on four. */
static void scene_coverage(const char *name, int samples, int mode)
{
	struct target t;

	target_make(&t, GL_RGBA8, 1, 1, samples);
	reset_state();
	rng_state = 13 + mode;
	for (int i = 0; i < 40; i++) {
		float alpha = 1.0f, value;

		glDisable(GL_SAMPLE_COVERAGE);
		glDisable(GL_SAMPLE_ALPHA_TO_COVERAGE);
		glDisable(GL_SAMPLE_MASK);
		if (i % 2) {
			switch (mode) {
			case 0:
				glEnable(GL_SAMPLE_COVERAGE);
				value = (float)(1 + rnd() % 3) / 4.0f;
				glSampleCoverage(value, rnd() & 1);
				break;
			case 1:
				glEnable(GL_SAMPLE_ALPHA_TO_COVERAGE);
				alpha = (float)(rnd() % 5) / 4.0f;
				break;
			case 2:
				glEnable(GL_SAMPLE_MASK);
				glSampleMaski(0, rnd() & 0xf);
				break;
			}
		}
		use_rnd(mode == 3 && (i % 2) ? prog_sample_mask : prog_flat, alpha, 0.0f);
		if (i % 7 == 0)
			full_quad();
		else
			rnd_triangle();
	}
	target_save(&t, 0, name, 0);
	target_free(&t);
}

/* Early tests asked for by the shader: an opaque case, and the discarding case where depth
 * is written although the colour is not. */
static void scene_early_tests(void)
{
	struct target t;

	target_make(&t, GL_RGBA8, 1, 1, 0);
	reset_state();
	glEnable(GL_DEPTH_TEST);
	rng_state = 20;
	for (int i = 0; i < 40; i++) {
		float z = layer_z(1 + rnd() % 62);

		use_rnd(i % 3 == 2 ? prog_early_discard : i % 3 == 1 ? prog_early : prog_flat, 1.0f, z);
		if (i % 9 == 0)
			full_quad();
		else
			rnd_triangle();
	}
	target_save(&t, 0, "early_fragment_tests", 1);
	target_free(&t);
}

/* A shader that writes to memory has to run for every fragment that passes the tests,
 * whether or not something drawn later ends up in front of it. With early tests, a fragment
 * that fails them must not write. `order` 0 hides the first writer behind a later opaque
 * draw, 1 behind a blended one, 2 behind one that discards part of itself. */
static void scene_memory(const char *name, GLuint prog, int early, int order)
{
	static uint32_t words[3 * SIZE * SIZE];
	static uint8_t px[SIZE * SIZE * 4];
	char memory_name[64];
	struct target t;
	GLuint buf;
	const uint32_t *got;

	memset(words, 0, sizeof(words));
	glGenBuffers(1, &buf);
	glBindBuffer(GL_SHADER_STORAGE_BUFFER, buf);
	glBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(words), words, GL_DYNAMIC_READ);
	glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, buf);

	target_make(&t, GL_RGBA8, 1, 1, 0);
	reset_state();
	glEnable(GL_DEPTH_TEST);

	/* A writer over the left three quarters... */
	use(prog, 200 / 255.0f, 40 / 255.0f, 40 / 255.0f, 1.0f, layer_z(32));
	glUniform1i(glGetUniformLocation(prog, "slot"), 0);
	rect(-1.0f, -1.0f, 0.5f, 1.0f);
	/* ...then something in front of all of it... */
	if (order == 1) {
		glEnable(GL_BLEND);
		glBlendFunc(GL_ONE, GL_ONE);
	}
	use(order == 2 ? prog_discard : prog_flat, 40 / 255.0f, 200 / 255.0f, 40 / 255.0f, 1.0f,
	    layer_z(16));
	full_quad();
	glDisable(GL_BLEND);
	if (early) {
		/* ...a writer behind that, which fails the early depth test... */
		use(prog, 200 / 255.0f, 200 / 255.0f, 40 / 255.0f, 1.0f, layer_z(48));
		glUniform1i(glGetUniformLocation(prog, "slot"), 1);
		rect(-0.5f, -1.0f, 1.0f, 1.0f);
	}
	/* ...and a writer in front of everything, in a band across the middle. */
	use(prog, 40 / 255.0f, 40 / 255.0f, 200 / 255.0f, 1.0f, layer_z(8));
	glUniform1i(glGetUniformLocation(prog, "slot"), 2);
	rect(-1.0f, -0.5f, 1.0f, 0.5f);
	/* Part of that is hidden in turn. */
	use(prog_flat, 200 / 255.0f, 40 / 255.0f, 200 / 255.0f, 1.0f, layer_z(4));
	rect(0.0f, 0.0f, 1.0f, 1.0f);

	target_save(&t, 0, name, 1);

	glFinish();
	glBindBuffer(GL_SHADER_STORAGE_BUFFER, buf);
	got = glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, sizeof(words), GL_MAP_READ_BIT);
	if (!got)
		die("map");
	for (int i = 0; i < SIZE * SIZE; i++) {
		px[i * 4 + 0] = got[i] ? 255 : 0;
		px[i * 4 + 1] = got[SIZE * SIZE + i] ? 255 : 0;
		px[i * 4 + 2] = got[2 * SIZE * SIZE + i] ? 255 : 0;
		px[i * 4 + 3] = 255;
	}
	glUnmapBuffer(GL_SHADER_STORAGE_BUFFER);
	snprintf(memory_name, sizeof(memory_name), "%s_words", name);
	save_pixels(px, memory_name, 1);

	glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, 0);
	glDeleteBuffers(1, &buf);
	target_free(&t);
}

static int has_ext(const char *name)
{
	GLint n;

	glGetIntegerv(GL_NUM_EXTENSIONS, &n);
	for (GLint i = 0; i < n; i++)
		if (!strcmp((const char *)glGetStringi(GL_EXTENSIONS, i), name))
			return 1;
	return 0;
}

int main(int argc, char **argv)
{
	static const EGLint cfg_attr[] = { EGL_SURFACE_TYPE, 0, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_NONE };
	EGLint ctx_attr[] = { EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 1, EGL_NONE };
	EGLConfig cfg = NULL;
	EGLContext ctx;
	EGLint n;
	GLint max_samples = 0, max_fs_buffers = 0;

	if (argc < 2) {
		fprintf(stderr, "usage: rendertest OUTDIR [DEVICE]\n");
		return 2;
	}
	outdir = argv[1];
	if (argc > 2) {
#ifdef HAVE_GBM
		int fd = open(argv[2], O_RDWR | O_CLOEXEC);
		struct gbm_device *gbm = fd < 0 ? NULL : gbm_create_device(fd);

		if (!gbm)
			die("cannot open the device");
		dpy = eglGetPlatformDisplay(EGL_PLATFORM_GBM_KHR, gbm, NULL);
#else
		die("built without GBM");
#endif
	} else {
		dpy = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL);
	}
	if (dpy == EGL_NO_DISPLAY || !eglInitialize(dpy, NULL, NULL))
		die("no display");
	eglBindAPI(EGL_OPENGL_ES_API);
	eglChooseConfig(dpy, cfg_attr, &cfg, 1, &n); /* none is fine: the context is configless */
	ctx = eglCreateContext(dpy, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, ctx_attr);
	if (ctx == EGL_NO_CONTEXT || !eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx))
		die("no OpenGL ES 3.1 context");
	glGetIntegerv(GL_MINOR_VERSION, &gl_minor);
	glGetIntegerv(GL_MAX_SAMPLES, &max_samples);
	glGetIntegerv(GL_MAX_FRAGMENT_SHADER_STORAGE_BLOCKS, &max_fs_buffers);
	fprintf(stderr, "renderer: %s\nversion:  %s\nmax samples: %d\nfragment storage blocks: %d\n",
		glGetString(GL_RENDERER), glGetString(GL_VERSION), max_samples, max_fs_buffers);

	prog_flat = link_program(VS, FS_FLAT);
	prog_discard = link_program(VS, FS_DISCARD);
	prog_mrt = link_program(VS, FS_MRT);
	prog_tex = link_program(VS, FS_TEX);
	prog_tex_lod = link_program(VS, FS_TEX_LOD);
	prog_deriv = link_program(VS, FS_DERIV);
	prog_early = link_program(VS_310, FS_EARLY);
	prog_early_discard = link_program(VS_310, FS_EARLY_DISCARD);
	if (has_ext("GL_OES_sample_variables"))
		prog_sample_mask = link_program(VS_310, FS_SAMPLE_MASK);
	if (max_fs_buffers >= 1) {
		prog_memory = link_program(VS_310, FS_MEMORY);
		prog_memory_early = link_program(VS_310, FS_MEMORY_EARLY);
	}
	glGenBuffers(1, &vbo);

	scene_opaque_overlap("opaque_overlap", GL_RGBA8, 0, 1);
	scene_opaque_overlap("opaque_overlap_free", GL_RGBA8, 0, 0);
	scene_opaque_overlap("opaque_overlap_rgb565", GL_RGB565, 0, 0);
	scene_opaque_overlap("opaque_overlap_rgb10a2", GL_RGB10_A2, 0, 1);
	scene_opaque_overlap("opaque_overlap_srgb", GL_SRGB8_ALPHA8, 0, 0);
	scene_opaque_overlap("opaque_overlap_r8", GL_R8, 0, 1);
	scene_opaque_layers();
	scene_opaque_depth("opaque_depth_less", GL_LESS, 0);
	scene_opaque_depth("opaque_depth_greater", GL_GREATER, 1);
	scene_opaque_depth("opaque_depth_always", GL_ALWAYS, 0);
	scene_opaque_depth_nowrite();
	scene_mixed("mixed", 0, 0, 1, 100, 80);
	scene_mixed("mixed_2", 0, 0, 1, 101, 200);
	scene_mixed("mixed_depth", 1, 0, 1, 102, 80);
	scene_mixed("mixed_depth_2", 1, 0, 1, 103, 200);
	scene_mixed("mixed_free", 0, 0, 0, 106, 200);
	scene_mixed("mixed_depth_free", 1, 0, 0, 107, 200);
	scene_discard_depth();
	scene_depth_prepass();
	scene_stencil();
	scene_scissor();
	scene_midframe_read();
	scene_mrt();
	scene_texture();
	scene_derivatives("texture_lod", prog_tex_lod, 0);
	scene_derivatives("derivatives", prog_deriv, 0);
	scene_points_lines();
	scene_early_tests();
	if (prog_memory) {
		scene_memory("memory_under_opaque", prog_memory, 0, 0);
		scene_memory("memory_under_blended", prog_memory, 0, 1);
		scene_memory("memory_under_discard", prog_memory, 0, 2);
		scene_memory("early_memory_under_opaque", prog_memory_early, 1, 0);
		scene_memory("early_memory_under_blended", prog_memory_early, 1, 1);
		scene_memory("early_memory_under_discard", prog_memory_early, 1, 2);
	}
	scene_coverage("one_sample_coverage", 0, 0);
	scene_coverage("one_sample_alpha_to_coverage", 0, 1);
	scene_coverage("one_sample_sample_mask", 0, 2);
	if (prog_sample_mask)
		scene_coverage("one_sample_shader_mask", 0, 3);
	if (max_samples >= 4) {
		scene_opaque_overlap("msaa4_opaque_overlap", GL_RGBA8, 4, 0);
		scene_mixed("msaa4_mixed", 0, 4, 0, 104, 80);
		scene_mixed("msaa4_mixed_depth", 1, 4, 0, 105, 80);
		scene_derivatives("msaa4_texture_lod", prog_tex_lod, 4);
		scene_coverage("msaa4_coverage", 4, 0);
		scene_coverage("msaa4_alpha_to_coverage", 4, 1);
		scene_coverage("msaa4_sample_mask", 4, 2);
		if (prog_sample_mask)
			scene_coverage("msaa4_shader_mask", 4, 3);
	}
	if (glGetError() != GL_NO_ERROR)
		die("GL error at the end");
	return 0;
}
