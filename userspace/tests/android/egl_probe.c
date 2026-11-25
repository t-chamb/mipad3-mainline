/*
 * Can EGL and OpenGL ES come up at all? Initialises the default display through the
 * system's EGL, lists what it reports, makes a pbuffer context current, clears and
 * reads a pixel back. For trying a driver from a shell (with Mesa's debug variables in
 * the environment) before SurfaceFlinger has to live with it.
 */
#include <stdio.h>
#include <EGL/egl.h>
#include <GLES2/gl2.h>

int main(void)
{
	static const EGLint cfg_attr[] = { EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
					   EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE };
	static const EGLint ctx_attr[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
	static const EGLint pb_attr[] = { EGL_WIDTH, 64, EGL_HEIGHT, 64, EGL_NONE };
	EGLDisplay dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
	EGLint major, minor, n = 0, total = 0;
	unsigned char px[4] = { 0 };
	EGLConfig cfg;
	EGLSurface surf;
	EGLContext ctx;

	if (!eglInitialize(dpy, &major, &minor)) {
		printf("eglInitialize failed: 0x%x\n", eglGetError());
		return 1;
	}
	printf("EGL %d.%d, vendor %s, version %s\n", major, minor, eglQueryString(dpy, EGL_VENDOR),
	       eglQueryString(dpy, EGL_VERSION));
	eglGetConfigs(dpy, NULL, 0, &total);
	if (!eglChooseConfig(dpy, cfg_attr, &cfg, 1, &n) || !n) {
		printf("no RGBA8888 pbuffer config (%d configs in all): 0x%x\n", total, eglGetError());
		return 2;
	}
	printf("%d configs, one chosen\n", total);
	surf = eglCreatePbufferSurface(dpy, cfg, pb_attr);
	ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, ctx_attr);
	if (surf == EGL_NO_SURFACE || ctx == EGL_NO_CONTEXT || !eglMakeCurrent(dpy, surf, surf, ctx)) {
		printf("surface/context/makeCurrent failed: 0x%x\n", eglGetError());
		return 3;
	}
	printf("GL_RENDERER %s\nGL_VERSION %s\n", glGetString(GL_RENDERER), glGetString(GL_VERSION));
	glClearColor(0.25f, 0.5f, 0.75f, 1.0f);
	glClear(GL_COLOR_BUFFER_BIT);
	glReadPixels(1, 1, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
	printf("pixel %u %u %u %u (expect 64 128 191 255), glGetError 0x%x\n", px[0], px[1], px[2], px[3], glGetError());
	eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
	eglTerminate(dpy);
	return 0;
}
