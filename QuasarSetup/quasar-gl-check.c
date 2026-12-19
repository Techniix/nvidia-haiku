/*
 * quasar-gl-check: OpenGL through Zink on NVK, and a short render test, for
 * Quasar Setup's verify (docs/QUASAR-SETUP.md, step d). In the quasar
 * package, which brings Mesa; Setup itself needs no GL, so it runs this as
 * its own process and cannot hang with the GPU.
 *
 * EGL's default display, an OpenGL 3.3 core context with no window (a
 * small pbuffer when surfaceless contexts are missing), then:
 *   renderer: <GL_RENDERER>
 *   version: <GL_VERSION>
 *   render: ok | <what went wrong>
 * The render test clears a 64x64 RGBA8 framebuffer to blue, draws a red
 * triangle over its lower-left half with a shader, and reads back one
 * pixel from each half.
 *
 * Exit 0 when the render test passes, 1 when it draws wrong pixels, 2 when
 * GL cannot be set up, 3 when the watchdog (20 s) fires.
 *
 * libEGL is loaded at run time, so the package needs nothing more than the
 * mesa it already requires, and the build needs no EGL headers.
 *
 * Copyright 2026, Quasar contributors. MIT licence.
 */

#include <dlfcn.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* The EGL needed (EGL 1.5, Khronos' egl.h values). */
typedef void *EGLDisplay;
typedef void *EGLConfig;
typedef void *EGLContext;
typedef void *EGLSurface;
typedef int EGLint;
typedef unsigned int EGLBoolean;
typedef unsigned int EGLenum;

#define EGL_DEFAULT_DISPLAY				((void *)0)
#define EGL_NO_DISPLAY					((EGLDisplay)0)
#define EGL_NO_CONTEXT					((EGLContext)0)
#define EGL_NO_SURFACE					((EGLSurface)0)
#define EGL_NONE						0x3038
#define EGL_RED_SIZE					0x3024
#define EGL_GREEN_SIZE					0x3023
#define EGL_BLUE_SIZE					0x3022
#define EGL_SURFACE_TYPE				0x3033
#define EGL_RENDERABLE_TYPE				0x3040
#define EGL_PBUFFER_BIT					0x0001
#define EGL_OPENGL_BIT					0x0008
#define EGL_OPENGL_API					0x30A2
#define EGL_EXTENSIONS					0x3055
#define EGL_WIDTH						0x3057
#define EGL_HEIGHT						0x3056
#define EGL_CONTEXT_MAJOR_VERSION		0x3098
#define EGL_CONTEXT_MINOR_VERSION		0x30FB
#define EGL_CONTEXT_OPENGL_PROFILE_MASK	0x30FD
#define EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT	0x00000001

#define EGL_FUNCTIONS(X) \
	X(EGLDisplay, eglGetDisplay, (void *)) \
	X(EGLBoolean, eglInitialize, (EGLDisplay, EGLint *, EGLint *)) \
	X(EGLBoolean, eglBindAPI, (EGLenum)) \
	X(EGLBoolean, eglChooseConfig, (EGLDisplay, const EGLint *, EGLConfig *, \
		EGLint, EGLint *)) \
	X(EGLContext, eglCreateContext, (EGLDisplay, EGLConfig, EGLContext, \
		const EGLint *)) \
	X(const char *, eglQueryString, (EGLDisplay, EGLint)) \
	X(EGLSurface, eglCreatePbufferSurface, (EGLDisplay, EGLConfig, \
		const EGLint *)) \
	X(EGLBoolean, eglMakeCurrent, (EGLDisplay, EGLSurface, EGLSurface, \
		EGLContext)) \
	X(EGLint, eglGetError, (void)) \
	X(void *, eglGetProcAddress, (const char *))

#define DECLARE_EGL(ret, name, args) static ret (*name) args;
EGL_FUNCTIONS(DECLARE_EGL)

/* The GL needed, without GL headers: entry points from eglGetProcAddress. */
typedef unsigned int GLenum;
typedef unsigned int GLuint;
typedef unsigned int GLbitfield;
typedef int GLint;
typedef int GLsizei;
typedef float GLfloat;
typedef char GLchar;
typedef unsigned char GLubyte;

#define GL_RENDERER				0x1F01
#define GL_VERSION				0x1F02
#define GL_COLOR_BUFFER_BIT		0x00004000
#define GL_TRIANGLES			0x0004
#define GL_RGBA					0x1908
#define GL_RGBA8				0x8058
#define GL_UNSIGNED_BYTE		0x1401
#define GL_FRAMEBUFFER			0x8D40
#define GL_RENDERBUFFER			0x8D41
#define GL_COLOR_ATTACHMENT0	0x8CE0
#define GL_FRAMEBUFFER_COMPLETE	0x8CD5
#define GL_VERTEX_SHADER		0x8B31
#define GL_FRAGMENT_SHADER		0x8B30
#define GL_COMPILE_STATUS		0x8B81
#define GL_LINK_STATUS			0x8B82

#define GL_FUNCTIONS(X) \
	X(const GLubyte *, GetString, (GLenum)) \
	X(void, GenFramebuffers, (GLsizei, GLuint *)) \
	X(void, BindFramebuffer, (GLenum, GLuint)) \
	X(void, GenRenderbuffers, (GLsizei, GLuint *)) \
	X(void, BindRenderbuffer, (GLenum, GLuint)) \
	X(void, RenderbufferStorage, (GLenum, GLenum, GLsizei, GLsizei)) \
	X(void, FramebufferRenderbuffer, (GLenum, GLenum, GLenum, GLuint)) \
	X(GLenum, CheckFramebufferStatus, (GLenum)) \
	X(void, Viewport, (GLint, GLint, GLsizei, GLsizei)) \
	X(void, ClearColor, (GLfloat, GLfloat, GLfloat, GLfloat)) \
	X(void, Clear, (GLbitfield)) \
	X(GLuint, CreateShader, (GLenum)) \
	X(void, ShaderSource, (GLuint, GLsizei, const GLchar *const *, const GLint *)) \
	X(void, CompileShader, (GLuint)) \
	X(void, GetShaderiv, (GLuint, GLenum, GLint *)) \
	X(GLuint, CreateProgram, (void)) \
	X(void, AttachShader, (GLuint, GLuint)) \
	X(void, LinkProgram, (GLuint)) \
	X(void, GetProgramiv, (GLuint, GLenum, GLint *)) \
	X(void, UseProgram, (GLuint)) \
	X(void, GenVertexArrays, (GLsizei, GLuint *)) \
	X(void, BindVertexArray, (GLuint)) \
	X(void, DrawArrays, (GLenum, GLint, GLsizei)) \
	X(void, ReadPixels, (GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *)) \
	X(void, Finish, (void))

#define DECLARE(ret, name, args) static ret (*gl##name) args;
GL_FUNCTIONS(DECLARE)


static void
Watchdog(int signal)
{
	(void)signal;
	static const char message[] = "render: no answer within 20 s\n";
	ssize_t written = write(STDOUT_FILENO, message, sizeof(message) - 1);
	(void)written;
	_exit(3);
}


static int
SetUp(void)
{
	void *egl = dlopen("libEGL.so.1", RTLD_NOW | RTLD_LOCAL);
	if (egl == NULL)
		egl = dlopen("libEGL.so", RTLD_NOW | RTLD_LOCAL);
	if (egl == NULL) {
		printf("render: no libEGL (Renga's mesa package)\n");
		return 0;
	}
#define LOAD_EGL(ret, name, args) \
	name = (ret (*) args)dlsym(egl, #name); \
	if (name == NULL) { \
		printf("render: libEGL has no " #name "\n"); \
		return 0; \
	}
	EGL_FUNCTIONS(LOAD_EGL)

	EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
	if (display == EGL_NO_DISPLAY || !eglInitialize(display, NULL, NULL)) {
		printf("render: no EGL display (error %#x)\n", eglGetError());
		return 0;
	}
	if (!eglBindAPI(EGL_OPENGL_API)) {
		printf("render: EGL has no OpenGL\n");
		return 0;
	}

	const EGLint configAttributes[] = {
		EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
		EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT,
		EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8,
		EGL_NONE
	};
	EGLConfig config;
	EGLint count = 0;
	if (!eglChooseConfig(display, configAttributes, &config, 1, &count)
		|| count == 0) {
		printf("render: no EGL configuration for OpenGL\n");
		return 0;
	}

	const EGLint contextAttributes[] = {
		EGL_CONTEXT_MAJOR_VERSION, 3,
		EGL_CONTEXT_MINOR_VERSION, 3,
		EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT,
		EGL_NONE
	};
	EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT,
		contextAttributes);
	if (context == EGL_NO_CONTEXT) {
		printf("render: no OpenGL 3.3 context (error %#x)\n", eglGetError());
		return 0;
	}

	const char *extensions = eglQueryString(display, EGL_EXTENSIONS);
	EGLSurface surface = EGL_NO_SURFACE;
	if (extensions == NULL
		|| strstr(extensions, "EGL_KHR_surfaceless_context") == NULL) {
		const EGLint pbufferAttributes[] = {
			EGL_WIDTH, 64, EGL_HEIGHT, 64, EGL_NONE
		};
		surface = eglCreatePbufferSurface(display, config, pbufferAttributes);
	}
	if (!eglMakeCurrent(display, surface, surface, context)) {
		printf("render: the context cannot be made current (error %#x)\n",
			eglGetError());
		return 0;
	}

	int missing = 0;
#define LOAD(ret, name, args) \
	gl##name = (ret (*) args)eglGetProcAddress("gl" #name); \
	if (gl##name == NULL) { \
		printf("render: gl" #name " is missing\n"); \
		missing = 1; \
	}
	GL_FUNCTIONS(LOAD)
	return !missing;
}


static GLuint
Shader(GLenum type, const char *source)
{
	GLuint shader = glCreateShader(type);
	glShaderSource(shader, 1, &source, NULL);
	glCompileShader(shader);
	GLint ok = 0;
	glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
	return ok ? shader : 0;
}


int
main(void)
{
	signal(SIGALRM, Watchdog);
	alarm(20);
	setvbuf(stdout, NULL, _IOLBF, 0);

	if (!SetUp())
		return 2;

	const GLubyte *renderer = glGetString(GL_RENDERER);
	const GLubyte *version = glGetString(GL_VERSION);
	printf("renderer: %s\n", renderer != NULL ? (const char *)renderer : "?");
	printf("version: %s\n", version != NULL ? (const char *)version : "?");

	GLuint framebuffer, renderbuffer, vertexArray;
	glGenFramebuffers(1, &framebuffer);
	glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
	glGenRenderbuffers(1, &renderbuffer);
	glBindRenderbuffer(GL_RENDERBUFFER, renderbuffer);
	glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, 64, 64);
	glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
		GL_RENDERBUFFER, renderbuffer);
	if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
		printf("render: the framebuffer is incomplete\n");
		return 2;
	}

	// The triangle (-1,-1), (1,-1), (-1,1): the lower-left half.
	GLuint vertex = Shader(GL_VERTEX_SHADER,
		"#version 330 core\n"
		"void main() {\n"
		"	vec2 p = vec2(gl_VertexID == 1 ? 1.0 : -1.0,\n"
		"		gl_VertexID == 2 ? 1.0 : -1.0);\n"
		"	gl_Position = vec4(p, 0.0, 1.0);\n"
		"}\n");
	GLuint fragment = Shader(GL_FRAGMENT_SHADER,
		"#version 330 core\n"
		"out vec4 color;\n"
		"void main() { color = vec4(1.0, 0.0, 0.0, 1.0); }\n");
	if (vertex == 0 || fragment == 0) {
		printf("render: a shader did not compile\n");
		return 2;
	}
	GLuint program = glCreateProgram();
	glAttachShader(program, vertex);
	glAttachShader(program, fragment);
	glLinkProgram(program);
	GLint linked = 0;
	glGetProgramiv(program, GL_LINK_STATUS, &linked);
	if (!linked) {
		printf("render: the shaders did not link\n");
		return 2;
	}

	glViewport(0, 0, 64, 64);
	glClearColor(0.0f, 0.0f, 1.0f, 1.0f);
	glClear(GL_COLOR_BUFFER_BIT);
	glUseProgram(program);
	glGenVertexArrays(1, &vertexArray);
	glBindVertexArray(vertexArray);
	glDrawArrays(GL_TRIANGLES, 0, 3);
	glFinish();

	unsigned char inside[4] = {0}, outside[4] = {0};
	glReadPixels(8, 8, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, inside);
	glReadPixels(56, 56, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, outside);

	int ok = inside[0] == 255 && inside[1] == 0 && inside[2] == 0
		&& outside[0] == 0 && outside[1] == 0 && outside[2] == 255;
	if (ok) {
		printf("render: ok\n");
		return 0;
	}
	printf("render: wrong pixels: triangle %u,%u,%u (want 255,0,0), "
		"background %u,%u,%u (want 0,0,255)\n", inside[0], inside[1],
		inside[2], outside[0], outside[1], outside[2]);
	return 1;
}
