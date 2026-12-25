/* An ordinary OpenGL ES program that knows nothing about Remix. Run it alone, then with the preload wrapper, and compare.
 * usage: gles_demo unity|ubo|mvp FRAMES OUT.ppm
 *   unity  ES 3: Unity's uniform names, texture tiling, shadow pass, post-processing pass, skinned mesh, cutout, additive glow, sky, UI
 *   ubo    the same scene with the matrices in a uniform buffer written through glMapBufferRange
 *   mvp    ES 2: one uMVPMatrix, client-side arrays, triangle strips, a 16-bit texture
 * REMIX_DEMO_WINDOW=NAME adds a second thread with that name. It draws a small window with a context of its own in the middle of each frame,
 * like Android's RenderThread or a web view, and its object names are the same numbers as the game's.
 * REMIX_DEMO_CLOUDS=1 adds a see-through cloud layer to the unity and ubo scenes.
 * REMIX_DEMO_HAND=1 adds a box around the camera that culls both sides, as some games hide the player, and a hand with its own field of view. */
#define _GNU_SOURCE
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <math.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int W = 640, H = 360; /* REMIX_DEMO_SIZE=WxH */
typedef struct { float m[16]; } Mat;
static Mat identity(void) { Mat r = { { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 } }; return r; }
static Mat mul(Mat a, Mat b) { Mat r; for (int c = 0; c < 4; ++c) for (int i = 0; i < 4; ++i) { r.m[c * 4 + i] = 0; for (int k = 0; k < 4; ++k) r.m[c * 4 + i] += a.m[k * 4 + i] * b.m[c * 4 + k]; } return r; }
static Mat translate(float x, float y, float z) { Mat r = identity(); r.m[12] = x; r.m[13] = y; r.m[14] = z; return r; }
static Mat scale(float x, float y, float z) { Mat r = identity(); r.m[0] = x; r.m[5] = y; r.m[10] = z; return r; }
static Mat rotateY(float a) { Mat r = identity(); r.m[0] = r.m[10] = cosf(a); r.m[8] = sinf(a); r.m[2] = -sinf(a); return r; }
static Mat perspective(float fov, float aspect, float n, float f) { Mat r; memset(&r, 0, sizeof r); float t = 1 / tanf(fov / 2); r.m[0] = t / aspect; r.m[5] = t; r.m[10] = (f + n) / (n - f); r.m[11] = -1; r.m[14] = 2 * f * n / (n - f); return r; }
static Mat ortho(float s, float n, float f) { Mat r = identity(); r.m[0] = r.m[5] = 1 / s; r.m[10] = 2 / (n - f); r.m[14] = (f + n) / (n - f); return r; }
static Mat lookAt(const float e[3], const float c[3]) {
  float f[3] = { c[0] - e[0], c[1] - e[1], c[2] - e[2] }, l = sqrtf(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]); for (int i = 0; i < 3; ++i) f[i] /= l;
  float s[3] = { -f[2], 0, f[0] }; l = sqrtf(s[0] * s[0] + s[2] * s[2]); s[0] /= l; s[2] /= l; float u[3] = { s[1] * f[2] - s[2] * f[1], s[2] * f[0] - s[0] * f[2], s[0] * f[1] - s[1] * f[0] };
  Mat r = identity(); for (int i = 0; i < 3; ++i) { r.m[i * 4] = s[i]; r.m[i * 4 + 1] = u[i]; r.m[i * 4 + 2] = -f[i]; } r.m[12] = -(s[0] * e[0] + s[1] * e[1] + s[2] * e[2]); r.m[13] = -(u[0] * e[0] + u[1] * e[1] + u[2] * e[2]); r.m[14] = f[0] * e[0] + f[1] * e[1] + f[2] * e[2]; return r;
}

static GLuint program(const char* vs, const char* fs) {
  GLuint p = glCreateProgram(); const char* src[2] = { vs, fs }; GLenum type[2] = { GL_VERTEX_SHADER, GL_FRAGMENT_SHADER };
  for (int i = 0; i < 2; ++i) { GLuint s = glCreateShader(type[i]); glShaderSource(s, 1, &src[i], NULL); glCompileShader(s); GLint ok; glGetShaderiv(s, GL_COMPILE_STATUS, &ok); if (!ok) { char log[1024]; glGetShaderInfoLog(s, sizeof log, NULL, log); printf("shader: %s\n", log); exit(1); } glAttachShader(p, s); }
  glLinkProgram(p); GLint ok; glGetProgramiv(p, GL_LINK_STATUS, &ok); if (!ok) { printf("link failed\n"); exit(1); } return p;
}
typedef struct { float p[3], n[3], t[2]; } V;
static int cubeMesh(V* v, unsigned short* idx) {
  static const float f[6][3] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } }; int n = 0;
  for (int i = 0; i < 6; ++i) { const float* a = f[i]; float u[3] = { a[1], a[2], a[0] }, w[3] = { a[1] * u[2] - a[2] * u[1], a[2] * u[0] - a[0] * u[2], a[0] * u[1] - a[1] * u[0] };
    for (int k = 0; k < 4; ++k) { float s = (k == 1 || k == 2) ? 1 : -1, t = k >= 2 ? 1 : -1; for (int c = 0; c < 3; ++c) { v[i * 4 + k].p[c] = (a[c] + u[c] * s + w[c] * t) * .5f; v[i * 4 + k].n[c] = a[c]; } v[i * 4 + k].t[0] = s * .5f + .5f; v[i * 4 + k].t[1] = t * .5f + .5f; }
    int q[6] = { 0, 1, 2, 0, 2, 3 }; for (int k = 0; k < 6; ++k) idx[n++] = (unsigned short)(i * 4 + q[k]); }
  return n;
}
static GLuint texture(int size, int kind) {
  unsigned char* p = malloc((size_t)(size * size * 4));
  for (int y = 0; y < size; ++y) for (int x = 0; x < size; ++x) { unsigned char* c = p + (y * size + x) * 4; int k = (x * 8 / size + y * 8 / size) & 1; float r = hypotf(x - size / 2.f + .5f, y - size / 2.f + .5f) / (size / 2.f);
    if (kind == 0) { c[0] = k ? 210 : 120; c[1] = k ? 205 : 118; c[2] = k ? 195 : 112; c[3] = 255; }                      /* tiles */
    if (kind == 1) { int e = x % 32 < 2 || y % 16 < 2 || ((y / 16) & 1 && (x + 16) % 32 < 2); c[0] = e ? 180 : 170; c[1] = e ? 170 : 70; c[2] = e ? 160 : 45; c[3] = 255; } /* bricks */
    if (kind == 2) { int bar = x % 16 < 5 || y % 16 < 5; c[0] = 60; c[1] = 140; c[2] = 60; c[3] = bar ? 255 : 0; }         /* fence */
    if (kind == 3) { float g = r < 1 ? 1 - r : 0; c[0] = (unsigned char)(255 * g); c[1] = (unsigned char)(160 * g); c[2] = (unsigned char)(50 * g); c[3] = 255; } /* glow */
    if (kind == 5) { float a = sinf(x * .35f) * sinf(y * .3f + x * .1f); c[0] = c[1] = c[2] = 255; c[3] = (unsigned char)(a > 0 ? 230 * a : 0); } /* clouds */
    if (kind == 4) { c[0] = (unsigned char)(90 + y * 90 / size); c[1] = (unsigned char)(130 + y * 70 / size); c[2] = 225; c[3] = 255; } } /* sky */
  GLuint t; glGenTextures(1, &t); glBindTexture(GL_TEXTURE_2D, t); glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, size, size, 0, GL_RGBA, GL_UNSIGNED_BYTE, p); glGenerateMipmap(GL_TEXTURE_2D); free(p); return t;
}
static void save(const char* path) {
  unsigned char* px = malloc((size_t)(W * H * 4)); glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px); FILE* f = fopen(path, "wb"); fprintf(f, "P6 %d %d 255\n", W, H);
  for (int y = H - 1; y >= 0; --y) for (int x = 0; x < W; ++x) fwrite(px + (y * W + x) * 4, 1, 3, f); fclose(f); free(px);
}
/* The second window. It exits with an error if anything but its own drawing shows up in it. */
static struct { EGLDisplay d; EGLConfig cfg; sem_t go, done; int on, stop, bad; pthread_t thread; } win;
static void* windowThread(void* unused) {
  (void)unused; EGLint pa[] = { EGL_WIDTH, 132, EGL_HEIGHT, 216, EGL_NONE }, xa[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE }; eglBindAPI(EGL_OPENGL_ES_API);
  EGLSurface s = eglCreatePbufferSurface(win.d, win.cfg, pa); EGLContext c = eglCreateContext(win.d, win.cfg, EGL_NO_CONTEXT, xa); if (!eglMakeCurrent(win.d, s, s, c)) win.bad = 1;
  GLuint p[3]; for (int i = 0; i < 3; ++i) p[i] = program("attribute vec2 position; uniform mat4 view; void main() { gl_Position = view * vec4(position, 0.0, 1.0); }", "precision mediump float; void main() { gl_FragColor = vec4(0.2, 0.4, 0.6, 1.0); }");
  GLuint names[40]; unsigned char junk[4096]; for (int i = 0; i < 4096; ++i) junk[i] = (unsigned char)(i * 73);
  for (;;) {
    sem_wait(&win.go); if (win.stop) break;
    glGenBuffers(40, names); for (int i = 0; i < 40; ++i) { glBindBuffer(GL_ARRAY_BUFFER, names[i]); glBufferData(GL_ARRAY_BUFFER, 4096, junk, GL_STREAM_DRAW); } glDeleteBuffers(40, names);
    glGenTextures(20, names); for (int i = 0; i < 20; ++i) { glBindTexture(GL_TEXTURE_2D, names[i]); glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 16, 16, 0, GL_RGBA, GL_UNSIGNED_BYTE, junk); } glDeleteTextures(20, names);
    glBindBuffer(GL_ARRAY_BUFFER, 0); glViewport(0, 0, 132, 216); glDisable(GL_DEPTH_TEST); static const float q[] = { -1, -1, 1, -1, -1, 1, 1, 1 }; Mat view = perspective(1, 1, 1, 9); view.m[0] = view.m[5] = 9; view.m[14] = 0; view.m[15] = 1;
    glUseProgram(p[0]); GLint at = glGetAttribLocation(p[0], "position"); glEnableVertexAttribArray((GLuint)at); glVertexAttribPointer((GLuint)at, 2, GL_FLOAT, GL_FALSE, 0, q); glUniformMatrix4fv(glGetUniformLocation(p[0], "view"), 1, GL_FALSE, view.m); glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    eglSwapBuffers(win.d, s);
    static unsigned char px[132 * 216 * 4]; glReadPixels(0, 0, 132, 216, GL_RGBA, GL_UNSIGNED_BYTE, px); int other = 0; for (int i = 0; i < 132 * 216; ++i) other += abs(px[i * 4] - 51) + abs(px[i * 4 + 1] - 102) + abs(px[i * 4 + 2] - 153) > 6; if (other > win.bad) win.bad = other;
    sem_post(&win.done);
  }
  eglMakeCurrent(win.d, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT); eglDestroyContext(win.d, c); eglDestroySurface(win.d, s); return NULL;
}
static void otherWindow(void) { if (win.on) { sem_post(&win.go); sem_wait(&win.done); } }
static GLenum firstError(void) { GLenum e = glGetError(); while (e && glGetError()) {} return e; }

static const char* kUiVs = "attribute vec2 a; uniform vec4 rect; void main() { gl_Position = vec4(rect.xy + a * rect.zw, 0.0, 1.0); }";
static const char* kUiFs = "precision mediump float; uniform vec4 fill; void main() { gl_FragColor = fill; }";
static GLuint uiProgram; static GLint uiRect, uiFill;
static void ui(void) {
  static const float q[] = { 0, 0, 1, 0, 0, 1, 1, 1 }; if (!uiProgram) { uiProgram = program(kUiVs, kUiFs); uiRect = glGetUniformLocation(uiProgram, "rect"); uiFill = glGetUniformLocation(uiProgram, "fill"); }
  glUseProgram(uiProgram); GLint at = glGetAttribLocation(uiProgram, "a"); glBindBuffer(GL_ARRAY_BUFFER, 0); glDisable(GL_DEPTH_TEST); glDisable(GL_CULL_FACE); glEnable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  glEnableVertexAttribArray((GLuint)at); glVertexAttribPointer((GLuint)at, 2, GL_FLOAT, GL_FALSE, 0, q);
  glUniform4f(uiRect, -.95f, .82f, .6f, .1f); glUniform4f(uiFill, 0, 0, 0, .6f); glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  glUniform4f(uiRect, -.94f, .835f, .4f, .07f); glUniform4f(uiFill, .9f, .1f, .1f, 1); glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  glDisable(GL_BLEND); glEnable(GL_DEPTH_TEST);
}

#define VS_HEAD "#version 300 es\n"
static const char* kLitVs = VS_HEAD "in highp vec3 in_POSITION0; in mediump vec3 in_NORMAL0; in highp vec2 in_TEXCOORD0; uniform vec4 hlslcc_mtx4x4unity_ObjectToWorld[4]; uniform vec4 hlslcc_mtx4x4unity_MatrixVP[4]; uniform vec4 _MainTex_ST; out vec2 uv; out vec3 n;\n"
  "void main() { vec4 w = hlslcc_mtx4x4unity_ObjectToWorld[0] * in_POSITION0.x + hlslcc_mtx4x4unity_ObjectToWorld[1] * in_POSITION0.y + hlslcc_mtx4x4unity_ObjectToWorld[2] * in_POSITION0.z + hlslcc_mtx4x4unity_ObjectToWorld[3];\n"
  "gl_Position = hlslcc_mtx4x4unity_MatrixVP[0] * w.x + hlslcc_mtx4x4unity_MatrixVP[1] * w.y + hlslcc_mtx4x4unity_MatrixVP[2] * w.z + hlslcc_mtx4x4unity_MatrixVP[3] * w.w; uv = in_TEXCOORD0 * _MainTex_ST.xy + _MainTex_ST.zw;\n"
  "n = mat3(hlslcc_mtx4x4unity_ObjectToWorld[0].xyz, hlslcc_mtx4x4unity_ObjectToWorld[1].xyz, hlslcc_mtx4x4unity_ObjectToWorld[2].xyz) * in_NORMAL0; }";
static const char* kUboVs = VS_HEAD "in highp vec3 in_POSITION0; in mediump vec3 in_NORMAL0; in highp vec2 in_TEXCOORD0; layout(std140) uniform UnityPerDraw { vec4 pad; mat4 unity_ObjectToWorld; mat4 unity_MatrixVP; }; uniform vec4 _MainTex_ST; out vec2 uv; out vec3 n;\n"
  "void main() { gl_Position = unity_MatrixVP * (unity_ObjectToWorld * vec4(in_POSITION0, 1.0)) + pad * 0.0; uv = in_TEXCOORD0 * _MainTex_ST.xy + _MainTex_ST.zw; n = mat3(unity_ObjectToWorld) * in_NORMAL0; }";
static const char* kLitFs = VS_HEAD "precision mediump float; in vec2 uv; in vec3 n; uniform sampler2D _MainTex; uniform vec4 _Color; out vec4 o; void main() { vec4 c = texture(_MainTex, uv) * _Color; o = vec4(c.rgb * (0.35 + 0.65 * max(dot(normalize(n), normalize(vec3(0.3, 0.9, 0.4))), 0.0)), c.a); }";
static const char* kCutFs = VS_HEAD "precision mediump float; in vec2 uv; in vec3 n; uniform sampler2D _MainTex; uniform vec4 _Color; out vec4 o; void main() { vec4 c = texture(_MainTex, uv) * _Color; if (c.a < 0.5) discard; o = vec4(c.rgb * (0.7 + 0.0 * n.x), 1.0); }";
static const char* kUnlitFs = VS_HEAD "precision mediump float; in vec2 uv; in vec3 n; uniform sampler2D _MainTex; uniform vec4 _Color; out vec4 o; void main() { o = texture(_MainTex, uv) * _Color + vec4(n * 0.0, 0.0); }";
static const char* kSkinVs = VS_HEAD "in highp vec3 in_POSITION0; in mediump vec3 in_NORMAL0; in highp vec2 in_TEXCOORD0; in float in_BLENDWEIGHT0; uniform mat4 bones[2]; uniform mat4 unity_ObjectToWorld; uniform mat4 unity_MatrixVP; out vec2 uv; out vec3 n;\n"
  "void main() { vec4 p = vec4(in_POSITION0, 1.0); p = mix(bones[0] * p, bones[1] * p, in_BLENDWEIGHT0); gl_Position = unity_MatrixVP * (unity_ObjectToWorld * p); uv = in_TEXCOORD0; n = in_NORMAL0; }";
static const char* kPostVs = VS_HEAD "out vec2 uv; void main() { vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2)); uv = p; gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0); }";
static const char* kPostFs = VS_HEAD "precision mediump float; in vec2 uv; uniform sampler2D _Scene; out vec4 o; void main() { o = vec4(texture(_Scene, uv).rgb * (1.0 - 0.3 * dot(uv - 0.5, uv - 0.5)), 1.0); }";

typedef struct { GLuint id; GLint world, vp, st, color; } Shader;
static int useUbo; static GLuint ubo;
static Shader shader(const char* vs, const char* fs) { Shader s; s.id = program(vs, fs); s.world = glGetUniformLocation(s.id, "hlslcc_mtx4x4unity_ObjectToWorld"); s.vp = glGetUniformLocation(s.id, "hlslcc_mtx4x4unity_MatrixVP"); s.st = glGetUniformLocation(s.id, "_MainTex_ST"); s.color = glGetUniformLocation(s.id, "_Color"); if (useUbo) glUniformBlockBinding(s.id, glGetUniformBlockIndex(s.id, "UnityPerDraw"), 3); return s; }
static void set(const Shader* s, Mat world, Mat vp, float tile, float r, float g, float b, float a) {
  glUseProgram(s->id); glUniform4f(s->st, tile, tile, 0, 0); glUniform4f(s->color, r, g, b, a);
  if (useUbo) { glBindBuffer(GL_UNIFORM_BUFFER, ubo); char* p = glMapBufferRange(GL_UNIFORM_BUFFER, 0, 144, GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_BUFFER_BIT); memset(p, 0, 16); memcpy(p + 16, world.m, 64); memcpy(p + 80, vp.m, 64); glUnmapBuffer(GL_UNIFORM_BUFFER); glBindBufferBase(GL_UNIFORM_BUFFER, 3, ubo); }
  else { glUniform4fv(s->world, 4, world.m); glUniform4fv(s->vp, 4, vp.m); }
}

static int unityScene(int frames, const char* out, EGLDisplay d, EGLSurface surf) {
  V v[24]; unsigned short idx[36]; int count = cubeMesh(v, idx);
  GLuint vao, vb, ib; glGenVertexArrays(1, &vao); glBindVertexArray(vao); glGenBuffers(1, &vb); glBindBuffer(GL_ARRAY_BUFFER, vb); glBufferData(GL_ARRAY_BUFFER, sizeof v, v, GL_STATIC_DRAW); glGenBuffers(1, &ib); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ib); glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof idx, idx, GL_STATIC_DRAW);
  glGenBuffers(1, &ubo); glBindBuffer(GL_UNIFORM_BUFFER, ubo); glBufferData(GL_UNIFORM_BUFFER, 144, NULL, GL_DYNAMIC_DRAW);
  const char* vs = useUbo ? kUboVs : kLitVs; Shader lit = shader(vs, kLitFs), cut = shader(vs, kCutFs), unlit = shader(vs, kUnlitFs);
  GLuint progs[3] = { lit.id, cut.id, unlit.id }; for (int i = 0; i < 3; ++i) { static const char* names[3] = { "in_POSITION0", "in_NORMAL0", "in_TEXCOORD0" }; for (int k = 0; k < 3; ++k) { GLint l = glGetAttribLocation(progs[i], names[k]); if (l != k) { glBindAttribLocation(progs[i], (GLuint)k, names[k]); } } glLinkProgram(progs[i]); if (useUbo) glUniformBlockBinding(progs[i], glGetUniformBlockIndex(progs[i], "UnityPerDraw"), 3); }
  Shader* all[3] = { &lit, &cut, &unlit }; for (int i = 0; i < 3; ++i) { all[i]->world = glGetUniformLocation(all[i]->id, "hlslcc_mtx4x4unity_ObjectToWorld"); all[i]->vp = glGetUniformLocation(all[i]->id, "hlslcc_mtx4x4unity_MatrixVP"); all[i]->st = glGetUniformLocation(all[i]->id, "_MainTex_ST"); all[i]->color = glGetUniformLocation(all[i]->id, "_Color"); }
  glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(V), (void*)0); glEnableVertexAttribArray(1); glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(V), (void*)12); glEnableVertexAttribArray(2); glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(V), (void*)24);

  /* a tube with two bones */
  enum { RINGS = 17, SIDES = 16 }; static float tube[RINGS * (SIDES + 1)][9]; static unsigned short tubeIdx[(RINGS - 1) * SIDES * 6]; int tn = 0;
  for (int r = 0; r < RINGS; ++r) for (int s = 0; s <= SIDES; ++s) { float a = s * 6.2831853f / SIDES, h = r / (float)(RINGS - 1); float* t = tube[r * (SIDES + 1) + s]; t[0] = cosf(a) * .22f; t[1] = h * 2; t[2] = sinf(a) * .22f; t[3] = cosf(a); t[4] = 0; t[5] = sinf(a); t[6] = s / (float)SIDES * 2; t[7] = h * 4; t[8] = h * h; }
  for (int r = 0; r + 1 < RINGS; ++r) for (int s = 0; s < SIDES; ++s) { unsigned short a = (unsigned short)(r * (SIDES + 1) + s), b = (unsigned short)(a + SIDES + 1); unsigned short q[6] = { a, b, (unsigned short)(a + 1), (unsigned short)(a + 1), b, (unsigned short)(b + 1) }; memcpy(tubeIdx + tn, q, sizeof q); tn += 6; }
  GLuint skin = program(kSkinVs, kLitFs), svao, sb[2]; glGenVertexArrays(1, &svao); glBindVertexArray(svao); glGenBuffers(2, sb); glBindBuffer(GL_ARRAY_BUFFER, sb[0]); glBufferData(GL_ARRAY_BUFFER, sizeof tube, tube, GL_STATIC_DRAW); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, sb[1]); glBufferData(GL_ELEMENT_ARRAY_BUFFER, tn * 2, tubeIdx, GL_STATIC_DRAW);
  { static const char* names[4] = { "in_POSITION0", "in_NORMAL0", "in_TEXCOORD0", "in_BLENDWEIGHT0" }; static const int at[4] = { 0, 12, 24, 32 }, size[4] = { 3, 3, 2, 1 }; for (int k = 0; k < 4; ++k) { GLint l = glGetAttribLocation(skin, names[k]); if (l >= 0) { glEnableVertexAttribArray((GLuint)l); glVertexAttribPointer((GLuint)l, size[k], GL_FLOAT, GL_FALSE, 36, (void*)(size_t)at[k]); } } }

  GLuint tiles = texture(128, 0), bricks = texture(128, 1), fence = texture(128, 2), glow = texture(64, 3), sky = texture(64, 4), clouds = texture(128, 5);
  GLuint scene, color, depth, shadow, shadowTex; glGenFramebuffers(1, &scene); glBindFramebuffer(GL_FRAMEBUFFER, scene); glGenTextures(1, &color); glBindTexture(GL_TEXTURE_2D, color); glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, W, H); glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color, 0);
  glGenRenderbuffers(1, &depth); glBindRenderbuffer(GL_RENDERBUFFER, depth); glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, W, H); glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, depth);
  glGenFramebuffers(1, &shadow); glBindFramebuffer(GL_FRAMEBUFFER, shadow); glGenTextures(1, &shadowTex); glBindTexture(GL_TEXTURE_2D, shadowTex); glTexStorage2D(GL_TEXTURE_2D, 1, GL_DEPTH_COMPONENT24, 256, 256); glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, shadowTex, 0);
  GLuint post = program(kPostVs, kPostFs), emptyVao; glGenVertexArrays(1, &emptyVao);
  glEnable(GL_DEPTH_TEST); glEnable(GL_CULL_FACE); GLenum err = 0;
  for (int f = 0; f < frames; ++f) {
    float t = f < frames / 2 ? f / (float)(frames / 2) : 1, a = -.9f + t * .5f, eye[3] = { sinf(a) * 7, 2.6f, cosf(a) * 7 }, at[3] = { 0, .8f, 0 };
    Mat vp = mul(perspective(.9f, W / (float)H, .1f, 200), lookAt(eye, at)); float leye[3] = { 4, 10, 5 }; Mat lvp = mul(ortho(8, 1, 30), lookAt(leye, at));
    Mat cubes[3] = { mul(translate(-1.6f, .75f, 0), mul(rotateY(.5f), scale(1.5f, 1.5f, 1.5f))), mul(translate(.7f, .5f, 1.4f), rotateY(t * 2)), mul(translate(.4f, 1, -2.2f), scale(5, 2, .3f)) };
    glBindVertexArray(vao); glActiveTexture(GL_TEXTURE0);
    glBindFramebuffer(GL_FRAMEBUFFER, shadow); glViewport(0, 0, 256, 256); glClear(GL_DEPTH_BUFFER_BIT); glBindTexture(GL_TEXTURE_2D, bricks);
    for (int i = 0; i < 3; ++i) { set(&lit, cubes[i], lvp, 1, 1, 1, 1, 1); glDrawElements(GL_TRIANGLES, count, GL_UNSIGNED_SHORT, 0); }
    glBindFramebuffer(GL_FRAMEBUFFER, scene); glViewport(0, 0, W, H); glClearColor(0, 0, 0, 1); glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glDisable(GL_CULL_FACE); glDepthMask(GL_FALSE); glBindTexture(GL_TEXTURE_2D, sky); set(&unlit, mul(translate(eye[0], eye[1], eye[2]), scale(100, 100, 100)), vp, 1, 1, 1, 1, 1); glDrawElements(GL_TRIANGLES, count, GL_UNSIGNED_SHORT, 0); glDepthMask(GL_TRUE); glEnable(GL_CULL_FACE);
    glBindTexture(GL_TEXTURE_2D, tiles); set(&lit, mul(translate(0, -.1f, 0), scale(14, .2f, 14)), vp, 3, 1, 1, 1, 1); glDrawElements(GL_TRIANGLES, count, GL_UNSIGNED_SHORT, 0);
    otherWindow();
    glBindTexture(GL_TEXTURE_2D, bricks); for (int i = 0; i < 3; ++i) { set(&lit, cubes[i], vp, i == 2 ? 2 : 1, i == 1 ? .4f : 1, i == 1 ? .7f : 1, 1, 1); glDrawElements(GL_TRIANGLES, count, GL_UNSIGNED_SHORT, 0); }
    glDisable(GL_CULL_FACE); glBindTexture(GL_TEXTURE_2D, fence); set(&cut, mul(translate(2.9f, .7f, .6f), mul(rotateY(1.0f), scale(2.4f, 1.4f, .02f))), vp, 1, 1, 1, 1, 1); glDrawElements(GL_TRIANGLES, count, GL_UNSIGNED_SHORT, 0);
    glBindVertexArray(svao); glBindTexture(GL_TEXTURE_2D, tiles); glUseProgram(skin); Mat bones[2] = { identity(), identity() }; float bend = .9f; bones[1].m[0] = cosf(bend); bones[1].m[1] = sinf(bend); bones[1].m[4] = -sinf(bend); bones[1].m[5] = cosf(bend); Mat sw = translate(-.2f, 0, 2.6f);
    glUniformMatrix4fv(glGetUniformLocation(skin, "bones"), 2, GL_FALSE, bones[0].m); glUniformMatrix4fv(glGetUniformLocation(skin, "unity_ObjectToWorld"), 1, GL_FALSE, sw.m); glUniformMatrix4fv(glGetUniformLocation(skin, "unity_MatrixVP"), 1, GL_FALSE, vp.m); glUniform4f(glGetUniformLocation(skin, "_Color"), 1, .55f, .25f, 1); glDrawElements(GL_TRIANGLES, tn, GL_UNSIGNED_SHORT, 0);
    if (getenv("REMIX_DEMO_CLOUDS")) { glBindVertexArray(vao); glDisable(GL_CULL_FACE); glEnable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA); glBindTexture(GL_TEXTURE_2D, clouds);
      set(&unlit, mul(translate(0, 12, 0), scale(160, .01f, 160)), vp, 4, 1, 1, 1, .9f); glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_SHORT, (void*)(size_t)24); glDisable(GL_BLEND); glEnable(GL_CULL_FACE); }
    glBindVertexArray(vao); glEnable(GL_BLEND); glBlendFunc(GL_ONE, GL_ONE); glDepthMask(GL_FALSE); glBindTexture(GL_TEXTURE_2D, glow); set(&unlit, mul(translate(-1.6f, 2.2f, 0), mul(rotateY(a), scale(1.4f, 1.4f, .01f))), vp, 1, 1, 1, 1, 1); glDrawElements(GL_TRIANGLES, count, GL_UNSIGNED_SHORT, 0); glDepthMask(GL_TRUE); glDisable(GL_BLEND); glEnable(GL_CULL_FACE);
    glBindFramebuffer(GL_FRAMEBUFFER, 0); glDisable(GL_DEPTH_TEST); glDisable(GL_CULL_FACE); glUseProgram(post); glBindTexture(GL_TEXTURE_2D, color); glBindVertexArray(emptyVao); glDrawArrays(GL_TRIANGLES, 0, 3); glEnable(GL_DEPTH_TEST);
    glBindVertexArray(0); ui(); glEnable(GL_CULL_FACE); GLenum e = firstError(); if (e && !err) { err = e; printf("GL error 0x%X in frame %d\n", e, f); }
    if (f == frames - 1) save(out);
    eglSwapBuffers(d, surf);
  }
  return err != 0;
}

static int mvpScene(int frames, const char* out, EGLDisplay d, EGLSurface surf) {
  GLuint p = program("attribute vec4 aPosition; attribute vec2 aTexCoord; attribute vec4 aColor; uniform mat4 uMVPMatrix; varying vec2 uv; varying vec4 c; void main() { gl_Position = uMVPMatrix * aPosition; uv = aTexCoord; c = aColor; }",
                     "precision mediump float; varying vec2 uv; varying vec4 c; uniform sampler2D uTexture; void main() { gl_FragColor = texture2D(uTexture, uv) * c; }");
  V v[24]; unsigned short idx[36]; int count = cubeMesh(v, idx); static const float floorV[4][3] = { { -6, 0, 6 }, { 6, 0, 6 }, { -6, 0, -6 }, { 6, 0, -6 } }, floorT[4][2] = { { 0, 0 }, { 6, 0 }, { 0, 6 }, { 6, 6 } };
  unsigned short px[32 * 32]; for (int y = 0; y < 32; ++y) for (int x = 0; x < 32; ++x) px[y * 32 + x] = ((x / 16 + y / 16) & 1) ? 0xE71C : 0x9CD3; GLuint t; glGenTextures(1, &t); glBindTexture(GL_TEXTURE_2D, t); glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 32, 32, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, px); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  GLuint pos = (GLuint)glGetAttribLocation(p, "aPosition"), uv = (GLuint)glGetAttribLocation(p, "aTexCoord"), col = (GLuint)glGetAttribLocation(p, "aColor"); GLint m = glGetUniformLocation(p, "uMVPMatrix"); GLenum err = 0;
  for (int f = 0; f < frames; ++f) {
    float q = f < frames / 2 ? f / (float)(frames / 2) : 1, a = .3f + q * .5f, eye[3] = { sinf(a) * 6, 2.5f, cosf(a) * 6 }, at[3] = { 0, .5f, 0 }; Mat vp = mul(perspective(.9f, W / (float)H, .1f, 100), lookAt(eye, at));
    glViewport(0, 0, W, H); glClearColor(.4f, .6f, .9f, 1); glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT); glEnable(GL_DEPTH_TEST); glEnable(GL_CULL_FACE); glUseProgram(p); glBindTexture(GL_TEXTURE_2D, t); glBindBuffer(GL_ARRAY_BUFFER, 0);
    glEnableVertexAttribArray(pos); glEnableVertexAttribArray(uv); glDisableVertexAttribArray(col); glVertexAttrib4f(col, 1, 1, 1, 1);
    glVertexAttribPointer(pos, 3, GL_FLOAT, GL_FALSE, 12, floorV); glVertexAttribPointer(uv, 2, GL_FLOAT, GL_FALSE, 8, floorT); glUniformMatrix4fv(m, 1, GL_FALSE, vp.m); glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    static const float tint[3][4] = { { 1, .25f, .2f, 1 }, { .2f, .8f, .3f, 1 }, { .25f, .4f, 1, 1 } }; glVertexAttribPointer(pos, 3, GL_FLOAT, GL_FALSE, sizeof(V), v[0].p); glVertexAttribPointer(uv, 2, GL_FLOAT, GL_FALSE, sizeof(V), v[0].t);
    otherWindow();
    for (int i = 0; i < 3; ++i) { glVertexAttrib4fv(col, tint[i]); Mat w = mul(translate(i * 1.8f - 1.8f, .5f + .2f * i, i * -.6f), mul(rotateY(i * .6f), scale(1, 1 + .4f * i, 1))), mvp = mul(vp, w); glUniformMatrix4fv(m, 1, GL_FALSE, mvp.m); glDrawElements(GL_TRIANGLES, count, GL_UNSIGNED_SHORT, idx); }
    if (getenv("REMIX_DEMO_HAND")) {
      Mat body = mul(vp, translate(eye[0], eye[1], eye[2])), hand = mul(perspective(.6f, W / (float)H, .01f, 10), mul(translate(.35f, -.25f, -1.6f), mul(rotateY(.7f), scale(.2f, .2f, .5f)))); static const float skin[4] = { .9f, .6f, .4f, 1 };
      glVertexAttrib4fv(col, skin); glCullFace(GL_FRONT_AND_BACK); glUniformMatrix4fv(m, 1, GL_FALSE, body.m); glDrawElements(GL_TRIANGLES, count, GL_UNSIGNED_SHORT, idx); glCullFace(GL_BACK);
      glClear(GL_DEPTH_BUFFER_BIT); glUniformMatrix4fv(m, 1, GL_FALSE, hand.m); glDrawElements(GL_TRIANGLES, count, GL_UNSIGNED_SHORT, idx);
    }
    ui(); GLenum e = firstError(); if (e && !err) { err = e; printf("GL error 0x%X in frame %d\n", e, f); }
    if (f == frames - 1) save(out);
    eglSwapBuffers(d, surf);
  }
  return err != 0;
}

int main(int argc, char** argv) {
  if (argc < 4) { printf("usage: %s unity|ubo|mvp FRAMES OUT.ppm\n", argv[0]); return 2; }
  if (getenv("REMIX_DEMO_SIZE")) sscanf(getenv("REMIX_DEMO_SIZE"), "%dx%d", &W, &H);
  int es2 = !strcmp(argv[1], "mvp"); useUbo = !strcmp(argv[1], "ubo");
  EGLDisplay d = eglGetDisplay(EGL_DEFAULT_DISPLAY); if (!eglInitialize(d, NULL, NULL)) { printf("no EGL\n"); return 77; }
  EGLint ca[] = { EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, es2 ? EGL_OPENGL_ES2_BIT : EGL_OPENGL_ES3_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_DEPTH_SIZE, 24, EGL_NONE }; EGLConfig cfg; EGLint n = 0; eglChooseConfig(d, ca, &cfg, 1, &n); if (!n) { printf("no config\n"); return 77; }
  EGLint pa[] = { EGL_WIDTH, W, EGL_HEIGHT, H, EGL_NONE }, xa[] = { EGL_CONTEXT_CLIENT_VERSION, es2 ? 2 : 3, EGL_NONE }; eglBindAPI(EGL_OPENGL_ES_API);
  EGLSurface s = eglCreatePbufferSurface(d, cfg, pa); EGLContext c = eglCreateContext(d, cfg, EGL_NO_CONTEXT, xa); if (!eglMakeCurrent(d, s, s, c)) { printf("no context\n"); return 77; }
  if (getenv("REMIX_DEMO_WINDOW")) { win.d = d; win.cfg = cfg; win.on = 1; sem_init(&win.go, 0, 0); sem_init(&win.done, 0, 0); pthread_create(&win.thread, NULL, windowThread, NULL); pthread_setname_np(win.thread, getenv("REMIX_DEMO_WINDOW")); }
  int bad = es2 ? mvpScene(atoi(argv[2]), argv[3], d, s) : unityScene(atoi(argv[2]), argv[3], d, s);
  if (win.on) { win.stop = 1; sem_post(&win.go); pthread_join(win.thread, NULL); printf("foreign pixels in the second window: %d\n", win.bad); bad |= win.bad > 0; }
  printf("%s, GL errors: %s\n", glGetString(GL_VERSION), bad ? "yes" : "none"); eglMakeCurrent(d, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT); eglDestroyContext(d, c); eglTerminate(d); return bad;
}
