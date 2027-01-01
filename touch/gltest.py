#!/usr/bin/env python3
"""Headless GPU check: open an EGL context on a render node (no display
needed), print the GL renderer and time a fill-rate test.

usage: gltest.py [frames]          (LIBGL_ALWAYS_SOFTWARE=1 for llvmpipe)
"""
import ctypes, ctypes.util, sys, time

egl = ctypes.CDLL(ctypes.util.find_library('EGL'))
gl = ctypes.CDLL(ctypes.util.find_library('GLESv2'))

EGL_PLATFORM_SURFACELESS_MESA = 0x31DD
EGL_OPENGL_ES_API = 0x30A0
EGL_CONTEXT_CLIENT_VERSION = 0x3098
EGL_NONE = 0x3038
GL_VENDOR, GL_RENDERER, GL_VERSION = 0x1F00, 0x1F01, 0x1F02
GL_FRAMEBUFFER, GL_RENDERBUFFER, GL_RGBA8 = 0x8D40, 0x8D41, 0x8058
GL_COLOR_ATTACHMENT0, GL_COLOR_BUFFER_BIT = 0x8CE0, 0x4000
GL_VERTEX_SHADER, GL_FRAGMENT_SHADER, GL_TRIANGLES, GL_FLOAT = 0x8B31, 0x8B30, 4, 0x1406
GL_ARRAY_BUFFER, GL_STATIC_DRAW, GL_BLEND = 0x8892, 0x88E4, 0x0BE2
GL_ONE = 1

egl.eglGetPlatformDisplay.restype = ctypes.c_void_p
egl.eglGetPlatformDisplay.argtypes = [ctypes.c_uint, ctypes.c_void_p, ctypes.c_void_p]
egl.eglInitialize.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p]
egl.eglCreateContext.restype = ctypes.c_void_p
egl.eglCreateContext.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p]
egl.eglMakeCurrent.argtypes = [ctypes.c_void_p] * 4
egl.eglQueryString.restype = ctypes.c_char_p
egl.eglQueryString.argtypes = [ctypes.c_void_p, ctypes.c_int]
gl.glGetString.restype = ctypes.c_char_p
gl.glCreateShader.restype = ctypes.c_uint
gl.glCreateProgram.restype = ctypes.c_uint

dpy = egl.eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, None, None)
major, minor = ctypes.c_int(), ctypes.c_int()
if not dpy or not egl.eglInitialize(dpy, ctypes.byref(major), ctypes.byref(minor)):
    sys.exit('EGL init failed')
egl.eglBindAPI(EGL_OPENGL_ES_API)
attrs = (ctypes.c_int * 3)(EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE)
ctx = egl.eglCreateContext(dpy, None, None, attrs)   # EGL_KHR_no_config_context
if not ctx or not egl.eglMakeCurrent(dpy, None, None, ctx):
    sys.exit('no context')
for n, e in (('vendor', GL_VENDOR), ('renderer', GL_RENDERER), ('version', GL_VERSION)):
    print(f'{n:9s}', gl.glGetString(e).decode())

W, H = 1080, 2340                       # the panel's size
fbo, rb = ctypes.c_uint(), ctypes.c_uint()
gl.glGenFramebuffers(1, ctypes.byref(fbo)); gl.glBindFramebuffer(GL_FRAMEBUFFER, fbo)
gl.glGenRenderbuffers(1, ctypes.byref(rb)); gl.glBindRenderbuffer(GL_RENDERBUFFER, rb)
gl.glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, W, H)
gl.glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb)
gl.glViewport(0, 0, W, H)


def shader(kind, src):
    s = gl.glCreateShader(kind)
    b = ctypes.c_char_p(src.encode())
    gl.glShaderSource(s, 1, ctypes.byref(b), None)
    gl.glCompileShader(s)
    return s


prog = gl.glCreateProgram()
gl.glAttachShader(prog, shader(GL_VERTEX_SHADER,
    '#version 300 es\nin vec2 p; void main(){gl_Position=vec4(p,0,1);}'))
gl.glAttachShader(prog, shader(GL_FRAGMENT_SHADER,
    '#version 300 es\nprecision mediump float; out vec4 c;'
    'void main(){c=vec4(fract(gl_FragCoord.xy/97.0),0.5,0.1);}'))
gl.glLinkProgram(prog); gl.glUseProgram(prog)
quad = (ctypes.c_float * 12)(-1, -1, 1, -1, -1, 1, -1, 1, 1, -1, 1, 1)
vbo = ctypes.c_uint()
gl.glGenBuffers(1, ctypes.byref(vbo)); gl.glBindBuffer(GL_ARRAY_BUFFER, vbo)
gl.glBufferData(GL_ARRAY_BUFFER, ctypes.sizeof(quad), quad, GL_STATIC_DRAW)
gl.glEnableVertexAttribArray(0)
gl.glVertexAttribPointer(0, 2, GL_FLOAT, 0, 0, None)
gl.glEnable(GL_BLEND); gl.glBlendFunc(GL_ONE, GL_ONE)

# one "frame" = clear + 8 blended full-screen layers, like a compositor
frames = int(sys.argv[1]) if len(sys.argv) > 1 else 60
gl.glFinish()
t = time.time()
for _ in range(frames):
    gl.glClear(GL_COLOR_BUFFER_BIT)
    for _ in range(8):
        gl.glDrawArrays(GL_TRIANGLES, 0, 6)
    gl.glFinish()
dt = time.time() - t
print(f'{frames} frames of 8 blended 1080x2340 layers: {frames / dt:.1f} fps')
