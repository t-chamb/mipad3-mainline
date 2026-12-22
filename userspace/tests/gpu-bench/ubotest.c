/*
 * ubotest: reads uniforms back through a fragment shader, one colour channel per uniform.
 *
 * The shader takes .x of u[0], .y of u[1], .z of u[2] and .w of u[3]; each is set to 1.0 and
 * everything else in the array to 0.25, so the pixel is ff ff ff ff when all sixteen floats
 * arrive. zink hands the array to the Vulkan driver as the first 16 words of a uniform
 * buffer, which makes the pixel show which of those words a driver delivered:
 * channel N is word 5 * N.
 *
 * ubotest      prints the pixel, exit status 0 if it is ff ff ff ff
 */
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <gbm.h>

static void die(const char *what)
{
	fprintf(stderr, "ubotest: %s failed (EGL 0x%x, GL 0x%x)\n", what, eglGetError(), glGetError());
	exit(2);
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

int main(void)
{
	int fd = open("/dev/dri/renderD128", O_RDWR | O_CLOEXEC);

	if (fd < 0) {
		perror("/dev/dri/renderD128");
		return 2;
	}

	struct gbm_device *gbm = gbm_create_device(fd);

	if (!gbm)
		die("gbm_create_device");

	EGLDisplay dpy = eglGetPlatformDisplay(EGL_PLATFORM_GBM_KHR, gbm, NULL);

	if (dpy == EGL_NO_DISPLAY || !eglInitialize(dpy, NULL, NULL))
		die("eglInitialize");
	eglBindAPI(EGL_OPENGL_ES_API);

	static const EGLint ctx_attr[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
	EGLContext ctx = eglCreateContext(dpy, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, ctx_attr);

	if (ctx == EGL_NO_CONTEXT || !eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx))
		die("context");

	GLuint fbo, tex;

	glGenFramebuffers(1, &fbo);
	glGenTextures(1, &tex);
	glBindTexture(GL_TEXTURE_2D, tex);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 16, 16, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
	glBindFramebuffer(GL_FRAMEBUFFER, fbo);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
	if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
		die("framebuffer");

	GLuint prog = glCreateProgram();
	GLint ok;

	glAttachShader(prog, shader(GL_VERTEX_SHADER,
				    "attribute vec2 pos;\n"
				    "void main() {\n\tgl_Position = vec4(pos * 2.0 - 1.0, 0.0, 1.0);\n}\n"));
	glAttachShader(prog, shader(GL_FRAGMENT_SHADER,
				    "precision highp float;\n"
				    "uniform vec4 u[4];\n"
				    "void main() {\n\tgl_FragColor = vec4(u[0].x, u[1].y, u[2].z, u[3].w);\n}\n"));
	glBindAttribLocation(prog, 0, "pos");
	glLinkProgram(prog);
	glGetProgramiv(prog, GL_LINK_STATUS, &ok);
	if (!ok)
		die("link");
	glUseProgram(prog);

	GLfloat u[16];

	for (int i = 0; i < 16; i++)
		u[i] = i % 5 ? 0.25f : 1.0f;
	glUniform4fv(glGetUniformLocation(prog, "u"), 4, u);

	static const GLfloat verts[] = { 0, 0, 1, 0, 0, 1, 1, 1 };

	glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, verts);
	glEnableVertexAttribArray(0);
	glViewport(0, 0, 16, 16);
	glClearColor(0.5f, 0.5f, 0.5f, 0.5f);
	glClear(GL_COLOR_BUFFER_BIT);
	glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

	unsigned char px[4];

	glReadPixels(8, 8, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
	printf("%s: %02x %02x %02x %02x\n", glGetString(GL_RENDERER), px[0], px[1], px[2], px[3]);
	return px[0] == 0xff && px[1] == 0xff && px[2] == 0xff && px[3] == 0xff ? 0 : 1;
}
