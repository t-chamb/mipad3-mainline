/*
 * fillbench: what one full-screen compositor pass costs on this GPU, split into its parts.
 *
 * Renders the way a wlroots compositor does (GLES2 on a GBM device, surfaceless context,
 * frame buffer = a LINEAR dma-buf bound to a renderbuffer) and times each variant with
 * glFinish:
 *   target   "dmabuf" (GBM, LINEAR, as scan-out buffers are) or "native" (a GL texture)
 *   start    "clear" (old contents not needed) or "keep" (old contents kept: a load)
 *   draw     none, a solid colour, a texture made in GL, a texture imported from a dma-buf
 *            (as client buffers are), each with nearest or linear filtering
 *
 * fillbench [DEVICE [WIDTH HEIGHT [FRAMES]]]     default /dev/dri/renderD128 1536 2048 12
 */
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <drm_fourcc.h>
#include <gbm.h>

static EGLDisplay dpy;
/* extension entry points come from eglGetProcAddress, libGLESv2 need not export them */
static void (*image_target_texture)(GLenum target, GLeglImageOES image);
static void (*image_target_renderbuffer)(GLenum target, GLeglImageOES image);
static struct gbm_device *gbm;
static int W = 1536, H = 2048, frames = 12;

static void die(const char *what)
{
	fprintf(stderr, "fillbench: %s (EGL 0x%x, GL 0x%x)\n", what, eglGetError(), glGetError());
	exit(1);
}

static double now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6;
}

static GLuint shader(GLenum type, const char *src)
{
	GLuint s = glCreateShader(type);
	GLint ok;

	glShaderSource(s, 1, &src, NULL);
	glCompileShader(s);
	glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
	if (!ok)
		die("shader");
	return s;
}

static GLuint program(const char *fs)
{
	static const char *vs = "attribute vec2 p; varying vec2 t;\n"
				"void main() { t = p * 0.5 + 0.5; gl_Position = vec4(p, 0.0, 1.0); }\n";
	GLuint prog = glCreateProgram();
	GLint ok;

	glAttachShader(prog, shader(GL_VERTEX_SHADER, vs));
	glAttachShader(prog, shader(GL_FRAGMENT_SHADER, fs));
	glBindAttribLocation(prog, 0, "p");
	glLinkProgram(prog);
	glGetProgramiv(prog, GL_LINK_STATUS, &ok);
	if (!ok)
		die("link");
	return prog;
}

/* A LINEAR dma-buf of the device, as an EGL image. */
static EGLImage dmabuf_image(int w, int h, uint32_t format, struct gbm_bo **out)
{
	uint64_t mod = DRM_FORMAT_MOD_LINEAR;
	struct gbm_bo *bo = gbm_bo_create_with_modifiers2(gbm, w, h, format, &mod, 1,
							  GBM_BO_USE_RENDERING);
	if (!bo)
		bo = gbm_bo_create(gbm, w, h, format, GBM_BO_USE_RENDERING | GBM_BO_USE_LINEAR);
	if (!bo)
		die("gbm_bo_create");

	int fd = gbm_bo_get_fd(bo);
	EGLAttrib attr[] = {
		EGL_WIDTH, w, EGL_HEIGHT, h, EGL_LINUX_DRM_FOURCC_EXT, format,
		EGL_DMA_BUF_PLANE0_FD_EXT, fd,
		EGL_DMA_BUF_PLANE0_OFFSET_EXT, gbm_bo_get_offset(bo, 0),
		EGL_DMA_BUF_PLANE0_PITCH_EXT, gbm_bo_get_stride(bo),
		EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT, (EGLAttrib)(gbm_bo_get_modifier(bo) & 0xffffffff),
		EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT, (EGLAttrib)(gbm_bo_get_modifier(bo) >> 32),
		EGL_NONE,
	};
	EGLImage img = eglCreateImage(dpy, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, NULL, attr);

	close(fd);
	if (img == EGL_NO_IMAGE)
		die("eglCreateImage");
	*out = bo;
	return img;
}

static void fill_texture(int w, int h)
{
	uint32_t *px = malloc((size_t)w * h * 4);

	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++)
			px[y * w + x] = 0xff000000u | ((x * 7 + y * 3) & 0xff) << 16 |
					((x ^ y) & 0xff) << 8 | ((x + y) & 0xff);
	glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px);
	free(px);
}

static GLuint texture(int w, int h, int from_dmabuf)
{
	GLuint tex;

	glGenTextures(1, &tex);
	glBindTexture(GL_TEXTURE_2D, tex);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	if (from_dmabuf) {
		struct gbm_bo *bo;
		EGLImage img = dmabuf_image(w, h, DRM_FORMAT_ABGR8888, &bo);

		image_target_texture(GL_TEXTURE_2D, img);
	} else {
		glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
	}
	if (glGetError())
		die("texture");
	fill_texture(w, h);
	return tex;
}

enum draw { DRAW_NONE, DRAW_SOLID, DRAW_TEX };

/* Median time of one pass: optional clear, optional full-screen quad, glFinish. */
static int layers = 1, blend;
static GLuint top_prog; /* if set, one more layer drawn opaque with it on top of the others */

static double pass(GLuint fbo, int clear, enum draw draw, GLuint prog, GLuint tex, GLenum filter)
{
	double t[64];

	glBindFramebuffer(GL_FRAMEBUFFER, fbo);
	glViewport(0, 0, W, H);
	if (draw == DRAW_TEX) {
		glBindTexture(GL_TEXTURE_2D, tex);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
	}
	if (draw != DRAW_NONE)
		glUseProgram(prog);

	for (int i = 0; i < frames + 2; i++) {
		double t0 = now_ms();

		if (clear) {
			glClearColor(0.1f * (i & 7), 0.2f, 0.3f, 1.0f);
			glClear(GL_COLOR_BUFFER_BIT);
		}
		if (draw != DRAW_NONE) {
			if (blend) {
				glEnable(GL_BLEND);
				glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
			}
			for (int l = 0; l < layers; l++)
				glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
			glDisable(GL_BLEND);
			if (top_prog) {
				glUseProgram(top_prog);
				glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
				glUseProgram(prog);
			}
		} else if (!clear) {
			/* nothing would be submitted at all: touch one pixel */
			glEnable(GL_SCISSOR_TEST);
			glScissor(i & 31, 0, 1, 1);
			glClear(GL_COLOR_BUFFER_BIT);
			glDisable(GL_SCISSOR_TEST);
		}
		glFinish();
		if (i >= 2)
			t[i - 2] = now_ms() - t0;
	}
	for (int i = 1; i < frames; i++)
		for (int j = i; j > 0 && t[j - 1] > t[j]; j--) {
			double x = t[j];

			t[j] = t[j - 1];
			t[j - 1] = x;
		}
	return t[frames / 2];
}

int main(int argc, char **argv)
{
	const char *dev = argc > 1 ? argv[1] : "/dev/dri/renderD128";

	if (argc > 3) {
		W = atoi(argv[2]);
		H = atoi(argv[3]);
	}
	if (argc > 4)
		frames = atoi(argv[4]);
	if (frames < 3 || frames > 64 || W < 16 || H < 16)
		return 2;

	int fd = open(dev, O_RDWR | O_CLOEXEC);

	if (fd < 0) {
		perror(dev);
		return 1;
	}
	gbm = gbm_create_device(fd);
	if (!gbm)
		die("gbm_create_device");
	dpy = eglGetPlatformDisplay(EGL_PLATFORM_GBM_KHR, gbm, NULL);
	if (dpy == EGL_NO_DISPLAY || !eglInitialize(dpy, NULL, NULL))
		die("eglInitialize");
	eglBindAPI(EGL_OPENGL_ES_API);

	static const EGLint ctx_attr[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
	EGLContext ctx = eglCreateContext(dpy, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, ctx_attr);

	if (ctx == EGL_NO_CONTEXT || !eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx))
		die("context");
	image_target_texture = (void (*)(GLenum, GLeglImageOES))eglGetProcAddress("glEGLImageTargetTexture2DOES");
	image_target_renderbuffer =
		(void (*)(GLenum, GLeglImageOES))eglGetProcAddress("glEGLImageTargetRenderbufferStorageOES");
	if (!image_target_texture || !image_target_renderbuffer)
		die("no GL_OES_EGL_image");
	printf("renderer: %s\nversion:  %s\ntarget:   %dx%d, %d frames per case, median ms per pass\n\n",
	       glGetString(GL_RENDERER), glGetString(GL_VERSION), W, H, frames);

	/* the two kinds of target */
	GLuint fbo[2], rb, ttex;
	struct gbm_bo *bo;
	EGLImage img = dmabuf_image(W, H, DRM_FORMAT_XRGB8888, &bo);

	glGenFramebuffers(2, fbo);
	glGenRenderbuffers(1, &rb);
	glBindRenderbuffer(GL_RENDERBUFFER, rb);
	image_target_renderbuffer(GL_RENDERBUFFER, img);
	glBindFramebuffer(GL_FRAMEBUFFER, fbo[0]);
	glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb);
	if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
		die("dmabuf framebuffer");

	glGenTextures(1, &ttex);
	glBindTexture(GL_TEXTURE_2D, ttex);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, W, H, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glBindFramebuffer(GL_FRAMEBUFFER, fbo[1]);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, ttex, 0);
	if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
		die("native framebuffer");

	static const GLfloat quad[] = { -1, -1, 1, -1, -1, 1, 1, 1 };

	glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, quad);
	glEnableVertexAttribArray(0);

	GLuint solid = program("precision mediump float;\n"
			       "void main() { gl_FragColor = vec4(0.2, 0.5, 0.7, 1.0); }\n");
	GLuint tex = program("precision mediump float; varying vec2 t; uniform sampler2D s;\n"
			     "void main() { gl_FragColor = vec4(texture2D(s, t).rgb, 1.0); }\n");
	GLuint tex_full = texture(W, H, 0);
	GLuint tex_full_dmabuf = texture(W, H, 1);
	GLuint tex_half_dmabuf = texture(W / 2, H / 2, 1);

	static const char *tname[] = { "dmabuf", "native" };
	static const char *sname[] = { "keep ", "clear" };

	for (int tg = 0; tg < 2; tg++)
		for (int clear = 0; clear < 2; clear++) {
			GLuint f = fbo[tg];

			printf("%s %s  nothing drawn              %7.2f\n", tname[tg], sname[clear],
			       pass(f, clear, DRAW_NONE, 0, 0, 0));
			printf("%s %s  solid colour               %7.2f\n", tname[tg], sname[clear],
			       pass(f, clear, DRAW_SOLID, solid, 0, 0));
			printf("%s %s  GL texture, nearest        %7.2f\n", tname[tg], sname[clear],
			       pass(f, clear, DRAW_TEX, tex, tex_full, GL_NEAREST));
			printf("%s %s  GL texture, linear         %7.2f\n", tname[tg], sname[clear],
			       pass(f, clear, DRAW_TEX, tex, tex_full, GL_LINEAR));
			printf("%s %s  dmabuf texture, nearest    %7.2f\n", tname[tg], sname[clear],
			       pass(f, clear, DRAW_TEX, tex, tex_full_dmabuf, GL_NEAREST));
			printf("%s %s  dmabuf texture, linear     %7.2f\n", tname[tg], sname[clear],
			       pass(f, clear, DRAW_TEX, tex, tex_full_dmabuf, GL_LINEAR));
			printf("%s %s  half-size dmabuf, linear   %7.2f\n", tname[tg], sname[clear],
			       pass(f, clear, DRAW_TEX, tex, tex_half_dmabuf, GL_LINEAR));
			fflush(stdout);
		}

	/* overdraw, as a compositor that draws back to front: is a hidden layer free? */
	GLuint texa = program("precision mediump float; varying vec2 t; uniform sampler2D s;\n"
			      "void main() { gl_FragColor = texture2D(s, t) * 0.999; }\n");

	printf("\ndmabuf target, old contents kept, dmabuf texture, linear:\n");
	for (blend = 0; blend < 2; blend++)
		for (layers = 1; layers <= 4; layers *= 2) {
			printf("  %d %s layer%s            %7.2f\n", layers, blend ? "blended" : "opaque ",
			       layers > 1 ? "s" : " ",
			       pass(fbo[0], 0, DRAW_TEX, blend ? texa : tex, tex_full_dmabuf, GL_LINEAR));
			fflush(stdout);
		}
	/* the same back to front order with an opaque layer on top: are the layers under it free? */
	top_prog = tex;
	for (blend = 0; blend < 2; blend++)
		for (layers = 1; layers <= 4; layers *= 4) {
			printf("  %d %s under 1 opaque      %7.2f\n", layers, blend ? "blended" : "opaque ",
			       pass(fbo[0], 0, DRAW_TEX, blend ? texa : tex, tex_full_dmabuf, GL_LINEAR));
			fflush(stdout);
		}
	top_prog = 0;
	layers = 1;
	blend = 0;
	return 0;
}
