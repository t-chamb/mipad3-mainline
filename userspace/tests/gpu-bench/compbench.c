/*
 * compbench: the frame phoc draws around one maximized client, piece by piece.
 *
 * phoc 0.54 (wlroots 0.19 GLES2 renderer) repaints the whole output for every client frame,
 * back to front, with these draws (taken from a GALLIUM_TRACE of phoc under Phosh, panel
 * 1536x2048 at scale 2):
 *   C  a rectangle over the whole output, blending off                    (the clear)
 *   W  a 1536x2048 ARGB texture over the whole output, blending on        (wallpaper)
 *   G  the client: a 768x940 XRGB dma-buf drawn 1536x1880, blending off
 *   P  a 1536x74 ARGB texture at the top, blending on                     (top panel)
 *   H  a 1536x2048 ARGB texture, blending on, of which only a strip at the bottom is on
 *      the output (the home bar); "F" draws it over the whole output instead
 * Target: a LINEAR XRGB8888 dma-buf bound to a renderbuffer, old contents kept, glFinish.
 * The shaders are the ones of wlroots. Nearest filtering, as in the trace.
 *
 * Single full-output draws with blending off, to tell what in a fragment shader costs:
 *   a  constant colour, mediump        b  constant colour, highp
 *   c  constant colour with one uniform float in it, highp
 *   d  uniform vec4 colour, mediump    (C is the same with highp)
 *   t  texture alone, highp            u  texture * uniform float (the ARGB shader)
 *   x  vec4(texture.rgb, 1.0) * uniform float (the XRGB shader)
 *
 * compbench [SCENE ...]     a scene is a string of the letters above, drawn in that order;
 *                           without arguments a fixed list of scenes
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

#define W 1536
#define H 2048
#define PANEL 74
#define CLIENT_H 1880
#define FRAMES 12

static EGLDisplay dpy;
static void (*image_target_texture)(GLenum target, GLeglImageOES image);
static void (*image_target_renderbuffer)(GLenum target, GLeglImageOES image);
static struct gbm_device *gbm;

static void die(const char *what)
{
	fprintf(stderr, "compbench: %s (EGL 0x%x, GL 0x%x)\n", what, eglGetError(), glGetError());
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

struct prog {
	GLuint id;
	GLint proj, tex_proj, color, alpha;
};

/* wlroots render/gles2/shaders: common.vert, quad.frag, tex_rgba.frag, tex_rgbx.frag */
static const char *precision = "#ifdef GL_FRAGMENT_PRECISION_HIGH\nprecision highp float;\n#else\nprecision mediump float;\n#endif\n";

static struct prog program(const char *fs_body)
{
	static const char *vs =
		"uniform mat3 proj;\nuniform mat3 tex_proj;\nattribute vec2 pos;\nvarying vec2 v_texcoord;\n"
		"void main() {\n\tvec3 pos3 = vec3(pos, 1.0);\n\tgl_Position = vec4(pos3 * proj, 1.0);\n"
		"\tv_texcoord = (pos3 * tex_proj).xy;\n}\n";
	static const char *head =
		"varying vec2 v_texcoord;\nuniform sampler2D tex;\nuniform float alpha;\nuniform vec4 color;\n";
	char fs[1024];
	struct prog p;
	GLint ok;

	snprintf(fs, sizeof(fs), "%s%s%s", precision, head, fs_body);
	p.id = glCreateProgram();
	glAttachShader(p.id, shader(GL_VERTEX_SHADER, vs));
	glAttachShader(p.id, shader(GL_FRAGMENT_SHADER, fs));
	glBindAttribLocation(p.id, 0, "pos");
	glLinkProgram(p.id);
	glGetProgramiv(p.id, GL_LINK_STATUS, &ok);
	if (!ok)
		die("link");
	p.proj = glGetUniformLocation(p.id, "proj");
	p.tex_proj = glGetUniformLocation(p.id, "tex_proj");
	p.color = glGetUniformLocation(p.id, "color");
	p.alpha = glGetUniformLocation(p.id, "alpha");
	return p;
}

static EGLImage dmabuf_image(int w, int h, uint32_t format)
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
	return img;
}

/* A texture of w x h: uploaded (as shm client buffers are) or a dma-buf of the given format.
 * a is the alpha every pixel gets, premultiplied. */
static GLuint texture(int w, int h, uint32_t dmabuf_format, unsigned a)
{
	uint32_t *px = malloc((size_t)w * h * 4);
	GLuint tex;

	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++)
			px[y * w + x] = a << 24 | (((x * 7 + y * 3) & 0xff) * a / 255) << 16 |
					(((x ^ y) & 0xff) * a / 255) << 8 | (((x + y) & 0xff) * a / 255);
	glGenTextures(1, &tex);
	glBindTexture(GL_TEXTURE_2D, tex);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	if (dmabuf_format) {
		/* filled by rendering into it once: a client would have drawn it on the GPU */
		GLuint fbo;

		image_target_texture(GL_TEXTURE_2D, dmabuf_image(w, h, dmabuf_format));
		glGenFramebuffers(1, &fbo);
		glBindFramebuffer(GL_FRAMEBUFFER, fbo);
		glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
		if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
			die("client framebuffer");
		glClearColor(0.3f, 0.6f, 0.2f, 1.0f);
		glClear(GL_COLOR_BUFFER_BIT);
		glFinish();
		glDeleteFramebuffers(1, &fbo);
	} else {
		glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
	}
	free(px);
	if (glGetError())
		die("texture");
	return tex;
}

static struct prog quad, rgba, rgbx;
/* variants of single draws, to tell what in a shader costs */
static struct prog v_const_m, v_const_h, v_unif1, v_tex_plain, v_unif4_m;
static GLuint tex_wall, tex_client, tex_panel, tex_home;

/* One draw: the unit quad placed at x, y, w, h in pixels of the output (y down). */
static void draw(const struct prog *p, GLuint tex, int blend, int x, int y, int w, int h)
{
	/* row-major, used as vec * mat like wlroots does: column-major upload of the transpose */
	const GLfloat sx = 2.0f * w / W, sy = -2.0f * h / H;
	const GLfloat tx = 2.0f * x / W - 1.0f, ty = 1.0f - 2.0f * y / H;
	const GLfloat proj[9] = { sx, 0, tx, 0, sy, ty, 0, 0, 1 };
	static const GLfloat ident[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };

	glUseProgram(p->id);
	glUniformMatrix3fv(p->proj, 1, GL_FALSE, proj);
	if (p->tex_proj >= 0)
		glUniformMatrix3fv(p->tex_proj, 1, GL_FALSE, ident);
	if (p->color >= 0)
		glUniform4f(p->color, 0.0f, 0.0f, 0.0f, 1.0f);
	if (p->alpha >= 0)
		glUniform1f(p->alpha, 1.0f);
	if (tex)
		glBindTexture(GL_TEXTURE_2D, tex);
	if (blend)
		glEnable(GL_BLEND);
	else
		glDisable(GL_BLEND);
	glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

static double scene(GLuint fbo, const char *s)
{
	double t[FRAMES];

	glBindFramebuffer(GL_FRAMEBUFFER, fbo);
	glViewport(0, 0, W, H);
	glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
	for (int i = 0; i < FRAMES + 2; i++) {
		double t0 = now_ms();

		for (const char *c = s; *c; c++)
			switch (*c) {
			case 'C': draw(&quad, 0, 0, 0, 0, W, H); break;
			case 'W': draw(&rgba, tex_wall, 1, 0, 0, W, H); break;
			case 'G': draw(&rgbx, tex_client, 0, 0, PANEL, W, CLIENT_H); break;
			case 'P': draw(&rgba, tex_panel, 1, 0, 0, W, PANEL); break;
			case 'H': draw(&rgba, tex_home, 1, 0, PANEL + CLIENT_H, W, H); break;
			case 'F': draw(&rgba, tex_home, 1, 0, 0, W, H); break;
			case 'a': draw(&v_const_m, 0, 0, 0, 0, W, H); break;
			case 'b': draw(&v_const_h, 0, 0, 0, 0, W, H); break;
			case 'c': draw(&v_unif1, 0, 0, 0, 0, W, H); break;
			case 'd': draw(&v_unif4_m, 0, 0, 0, 0, W, H); break;
			case 't': draw(&v_tex_plain, tex_wall, 0, 0, 0, W, H); break;
			case 'u': draw(&rgba, tex_wall, 0, 0, 0, W, H); break;
			case 'x': draw(&rgbx, tex_wall, 0, 0, 0, W, H); break;
			default: die("scene letter");
			}
		glFinish();
		if (i >= 2)
			t[i - 2] = now_ms() - t0;
	}
	for (int i = 1; i < FRAMES; i++)
		for (int j = i; j > 0 && t[j - 1] > t[j]; j--) {
			double x = t[j];

			t[j] = t[j - 1];
			t[j - 1] = x;
		}
	return t[FRAMES / 2];
}

int main(int argc, char **argv)
{
	int fd = open("/dev/dri/renderD128", O_RDWR | O_CLOEXEC);

	if (fd < 0) {
		perror("/dev/dri/renderD128");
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
	printf("renderer: %s\nversion:  %s\ntarget:   %dx%d, median ms per frame of %d\n\n",
	       glGetString(GL_RENDERER), glGetString(GL_VERSION), W, H, FRAMES);

	GLuint fbo, rb;

	glGenFramebuffers(1, &fbo);
	glGenRenderbuffers(1, &rb);
	glBindRenderbuffer(GL_RENDERBUFFER, rb);
	image_target_renderbuffer(GL_RENDERBUFFER, dmabuf_image(W, H, DRM_FORMAT_XRGB8888));
	glBindFramebuffer(GL_FRAMEBUFFER, fbo);
	glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb);
	if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
		die("framebuffer");

	static const GLfloat verts[] = { 0, 0, 1, 0, 0, 1, 1, 1 };

	glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, verts);
	glEnableVertexAttribArray(0);

	quad = program("void main() {\n\tgl_FragColor = color;\n}\n");
	rgba = program("void main() {\n\tgl_FragColor = texture2D(tex, v_texcoord) * alpha;\n}\n");
	rgbx = program("void main() {\n\tgl_FragColor = vec4(texture2D(tex, v_texcoord).rgb, 1.0) * alpha;\n}\n");
	v_const_h = program("void main() {\n\tgl_FragColor = vec4(0.2, 0.5, 0.7, 1.0);\n}\n");
	v_unif1 = program("void main() {\n\tgl_FragColor = vec4(0.2, 0.5, 0.7, alpha);\n}\n");
	v_tex_plain = program("void main() {\n\tgl_FragColor = texture2D(tex, v_texcoord);\n}\n");
	precision = "precision mediump float;\n";
	v_const_m = program("void main() {\n\tgl_FragColor = vec4(0.2, 0.5, 0.7, 1.0);\n}\n");
	v_unif4_m = program("void main() {\n\tgl_FragColor = color;\n}\n");
	tex_wall = texture(W, H, 0, 255);
	tex_client = texture(W / 2, CLIENT_H / 2, DRM_FORMAT_XRGB8888, 255);
	tex_panel = texture(W, PANEL, 0, 255);
	tex_home = texture(W, H, 0, 128);

	static const char *fixed[] = { "C", "G", "CG", "W", "CW", "WG", "CWG", "CWGP", "CWGPH", "CWGPF", "CGPH" };

	if (argc > 1)
		for (int i = 1; i < argc; i++) {
			printf("%-8s %7.2f\n", argv[i], scene(fbo, argv[i]));
			fflush(stdout);
		}
	else
		for (unsigned i = 0; i < sizeof(fixed) / sizeof(fixed[0]); i++) {
			printf("%-8s %7.2f\n", fixed[i], scene(fbo, fixed[i]));
			fflush(stdout);
		}
	return 0;
}
