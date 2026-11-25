/*
 * GLES 2 smoke test without a window system: EGL on the surfaceless platform (or on a
 * GBM device given as argument), a 256x256 RGBA framebuffer object, one triangle, and
 * a check of the pixels read back.
 *
 * usage: gles_tri [surfaceless | /dev/dri/DEVICE] [es3]
 * Exit status 0 only if every sampled pixel has the expected value.
 */
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ucontext.h>
#include <unistd.h>

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <gbm.h>

#define W 256
#define H 256

static const char *vs_src =
	"attribute vec2 pos;\n"
	"attribute vec3 col;\n"
	"varying vec3 v_col;\n"
	"void main() { v_col = col; gl_Position = vec4(pos, 0.0, 1.0); }\n";

static const char *fs_src =
	"precision mediump float;\n"
	"varying vec3 v_col;\n"
	"void main() { gl_FragColor = vec4(v_col, 1.0); }\n";

/*
 * No debugger on the target: on a crash print where it happened (program counter, link
 * register and the frame-pointer chain, each with the mapping it falls into), for
 * addr2line on the host.
 */
static const char *stage = "start";

static void where(unsigned long addr, const char *what)
{
	char line[512];
	FILE *f = fopen("/proc/self/maps", "r");

	while (f && fgets(line, sizeof(line), f)) {
		unsigned long lo, hi, off;
		char perms[8], path[256] = "";

		if (sscanf(line, "%lx-%lx %7s %lx %*s %*s %255s", &lo, &hi, perms, &off, path) >= 4 &&
		    addr >= lo && addr < hi) {
			fprintf(stderr, "  %-3s %#lx = %s + %#lx\n", what, addr, path,
				addr - lo + off);
			fclose(f);
			return;
		}
	}
	if (f)
		fclose(f);
	fprintf(stderr, "  %-3s %#lx (no mapping)\n", what, addr);
}

static void crashed(int sig, siginfo_t *si, void *ctx)
{
	ucontext_t *uc = ctx;
	unsigned long *fp = (unsigned long *)uc->uc_mcontext.regs[29];
	int i;

	fprintf(stderr, "signal %d at stage \"%s\", fault address %p\n", sig, stage, si->si_addr);
	where(uc->uc_mcontext.pc, "pc");
	where(uc->uc_mcontext.regs[30], "lr");
	for (i = 0; i < 24 && fp && !((unsigned long)fp & 7); i++) {
		unsigned long next = fp[0], ret = fp[1];

		if (!ret)
			break;
		where(ret, "fp");
		if (next <= (unsigned long)fp)
			break;
		fp = (unsigned long *)next;
	}
	_exit(128 + sig);
}

static GLuint shader(GLenum type, const char *src)
{
	GLuint s = glCreateShader(type);
	GLint ok = 0;

	glShaderSource(s, 1, &src, NULL);
	glCompileShader(s);
	glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
	if (!ok) {
		char log[512];

		glGetShaderInfoLog(s, sizeof(log), NULL, log);
		fprintf(stderr, "shader: %s\n", log);
		exit(1);
	}
	return s;
}

static int near(int a, int b)
{
	return abs(a - b) <= 2;
}

static int check(const unsigned char *px, int x, int y, int r, int g, int b, const char *what)
{
	const unsigned char *p = px + 4 * (y * W + x);
	int ok = near(p[0], r) && near(p[1], g) && near(p[2], b) && p[3] == 255;

	printf("  %-22s (%3d,%3d): %3d %3d %3d %3d  expected %3d %3d %3d 255  %s\n",
	       what, x, y, p[0], p[1], p[2], p[3], r, g, b, ok ? "ok" : "WRONG");
	return ok;
}

int main(int argc, char **argv)
{
	const char *target = argc > 1 ? argv[1] : "surfaceless";
	int es = argc > 2 && !strcmp(argv[2], "es3") ? 3 : 2;
	EGLint ctx_attr[] = { EGL_CONTEXT_CLIENT_VERSION, es, EGL_NONE };
	EGLint cfg_attr[] = { EGL_SURFACE_TYPE, EGL_DONT_CARE,
			      EGL_RENDERABLE_TYPE, es == 3 ? EGL_OPENGL_ES3_BIT : EGL_OPENGL_ES2_BIT,
			      EGL_NONE };
	static unsigned char px[4 * W * H];
	EGLDisplay dpy;
	EGLConfig cfg = NULL;
	EGLContext ctx;
	EGLint major, minor, n = 0;
	GLuint prog, tex, fbo;
	int ok = 1;

	/* a triangle that covers the middle; one flat colour so the centre is exact */
	static const GLfloat verts[] = {
		-0.8f, -0.8f,  1.0f, 0.5f, 0.25f,
		 0.8f, -0.8f,  1.0f, 0.5f, 0.25f,
		 0.0f,  0.8f,  1.0f, 0.5f, 0.25f,
	};

	struct sigaction sa = { .sa_sigaction = crashed, .sa_flags = SA_SIGINFO };

	sigaction(SIGSEGV, &sa, NULL);
	sigaction(SIGBUS, &sa, NULL);
	sigaction(SIGABRT, &sa, NULL);
	sigaction(SIGILL, &sa, NULL);

	if (!strcmp(target, "surfaceless")) {
		dpy = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL);
	} else {
		int fd = open(target, O_RDWR | O_CLOEXEC);
		struct gbm_device *gbm = fd >= 0 ? gbm_create_device(fd) : NULL;

		if (!gbm) {
			perror(target);
			return 1;
		}
		dpy = eglGetPlatformDisplay(EGL_PLATFORM_GBM_KHR, gbm, NULL);
	}
	if (dpy == EGL_NO_DISPLAY || !eglInitialize(dpy, &major, &minor)) {
		fprintf(stderr, "EGL: no display on %s (error %#x)\n", target, eglGetError());
		return 1;
	}
	printf("EGL %d.%d on %s, vendor %s\n", major, minor, target, eglQueryString(dpy, EGL_VENDOR));
	fflush(stdout);

	stage = "choose config";
	eglBindAPI(EGL_OPENGL_ES_API);
	if (!eglChooseConfig(dpy, cfg_attr, &cfg, 1, &n) || n < 1)
		cfg = EGL_NO_CONFIG_KHR;	/* EGL_KHR_no_config_context */
	stage = "create context";
	ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, ctx_attr);
	stage = "make current";
	if (ctx == EGL_NO_CONTEXT || !eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx)) {
		fprintf(stderr, "EGL: no ES %d context (error %#x)\n", es, eglGetError());
		return 1;
	}
	printf("GL_VENDOR   %s\nGL_RENDERER %s\nGL_VERSION  %s\nGLSL        %s\n",
	       glGetString(GL_VENDOR), glGetString(GL_RENDERER), glGetString(GL_VERSION),
	       glGetString(GL_SHADING_LANGUAGE_VERSION));

	fflush(stdout);
	stage = "framebuffer object";
	glGenTextures(1, &tex);
	glBindTexture(GL_TEXTURE_2D, tex);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, W, H, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glGenFramebuffers(1, &fbo);
	glBindFramebuffer(GL_FRAMEBUFFER, fbo);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
	if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
		fprintf(stderr, "framebuffer incomplete\n");
		return 1;
	}

	stage = "shaders";
	prog = glCreateProgram();
	glAttachShader(prog, shader(GL_VERTEX_SHADER, vs_src));
	glAttachShader(prog, shader(GL_FRAGMENT_SHADER, fs_src));
	glBindAttribLocation(prog, 0, "pos");
	glBindAttribLocation(prog, 1, "col");
	glLinkProgram(prog);
	glGetProgramiv(prog, GL_LINK_STATUS, &n);
	if (!n) {
		fprintf(stderr, "program does not link\n");
		return 1;
	}
	glUseProgram(prog);

	stage = "draw";
	glViewport(0, 0, W, H);
	glClearColor(0.0f, 0.25f, 0.5f, 1.0f);
	glClear(GL_COLOR_BUFFER_BIT);
	glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 5 * sizeof(GLfloat), verts);
	glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 5 * sizeof(GLfloat), verts + 2);
	glEnableVertexAttribArray(0);
	glEnableVertexAttribArray(1);
	glDrawArrays(GL_TRIANGLES, 0, 3);
	glFinish();

	stage = "read pixels";
	glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px);
	n = glGetError();
	if (n) {
		fprintf(stderr, "GL error %#x\n", n);
		return 1;
	}

	ok &= check(px, W / 2, H / 2, 255, 128, 64, "centre (triangle)");
	ok &= check(px, W / 2, 40, 255, 128, 64, "low middle (triangle)");
	ok &= check(px, 4, 4, 0, 64, 128, "corner (clear)");
	ok &= check(px, W - 5, H - 5, 0, 64, 128, "far corner (clear)");
	ok &= check(px, 40, H - 40, 0, 64, 128, "beside the apex");

	printf("%s\n", ok ? "PASS" : "FAIL");
	return !ok;
}
