/* One shader, one batch: rounded shapes, text and page textures all go
 * through the same vertex format, so a whole frame is a handful of draws. */
#include "pagemoth.h"
#include <SDL3/SDL_opengl.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define GL_FUNCS(X) X(Viewport) X(ClearColor) X(Clear) X(Enable) X(Disable) X(BlendFunc) X(Scissor) \
	X(GenTextures) X(DeleteTextures) X(BindTexture) X(TexImage2D) X(TexSubImage2D) X(TexParameteri) X(PixelStorei) X(DrawArrays) X(GetString) \
	X(CopyTexSubImage2D) X(ReadPixels)
#define GL_EXTS(X) X(PFNGLCREATESHADERPROC, CreateShader) X(PFNGLSHADERSOURCEPROC, ShaderSource) \
	X(PFNGLCOMPILESHADERPROC, CompileShader) X(PFNGLGETSHADERIVPROC, GetShaderiv) X(PFNGLGETSHADERINFOLOGPROC, GetShaderInfoLog) \
	X(PFNGLCREATEPROGRAMPROC, CreateProgram) X(PFNGLATTACHSHADERPROC, AttachShader) X(PFNGLLINKPROGRAMPROC, LinkProgram) \
	X(PFNGLGETPROGRAMIVPROC, GetProgramiv) X(PFNGLUSEPROGRAMPROC, UseProgram) X(PFNGLGETUNIFORMLOCATIONPROC, GetUniformLocation) \
	X(PFNGLUNIFORM1IPROC, Uniform1i) X(PFNGLUNIFORM1FPROC, Uniform1f) X(PFNGLUNIFORM2FPROC, Uniform2f) X(PFNGLUNIFORM3FPROC, Uniform3f) \
	X(PFNGLGENBUFFERSPROC, GenBuffers) X(PFNGLBINDBUFFERPROC, BindBuffer) X(PFNGLBUFFERDATAPROC, BufferData) \
	X(PFNGLGENVERTEXARRAYSPROC, GenVertexArrays) X(PFNGLBINDVERTEXARRAYPROC, BindVertexArray) \
	X(PFNGLENABLEVERTEXATTRIBARRAYPROC, EnableVertexAttribArray) X(PFNGLVERTEXATTRIBPOINTERPROC, VertexAttribPointer) \
	X(PFNGLBINDATTRIBLOCATIONPROC, BindAttribLocation) X(PFNGLACTIVETEXTUREPROC, ActiveTexture) \
	X(PFNGLGENFRAMEBUFFERSPROC, GenFramebuffers) X(PFNGLBINDFRAMEBUFFERPROC, BindFramebuffer) \
	X(PFNGLFRAMEBUFFERTEXTURE2DPROC, FramebufferTexture2D) X(PFNGLCHECKFRAMEBUFFERSTATUSPROC, CheckFramebufferStatus) \
	X(PFNGLDELETEFRAMEBUFFERSPROC, DeleteFramebuffers)

static struct {
#define F(n) __typeof__(&gl##n) n;
	GL_FUNCS(F)
#undef F
#define F(t, n) t n;
	GL_EXTS(F)
#undef F
} gl;

typedef struct { float x, y, u, v; uint8_t c[4]; float p[4], mode; } Vert;
enum { M_FILL, M_GLYPH, M_PAGE, M_PAPER, M_BORDER, M_SHADOW, M_GLASS, M_DOWN, M_UP, M_IMAGE, M_SCENE, M_LIGHT, M_WASHI, M_SNAP, M_LEAVES, M_AGED };
#define LEVELS 3 /* the backdrop is blurred at 1/2, 1/4 and 1/8 size */
#define BATCH 6144

static SDL_GLContext glctx;
static GLuint prog, scenery, piece, vbo, vao, atlas, bound;
static GLint u_view, u_dark, u_keep, u_paper, u_bg, u_fg, u_screen, u_lens;
static struct { GLint view, dark, screen; } sc; /* the same, in the scenery program */
static GLint piece_view;
static float frame_dark;
enum { P_MAIN, P_SCENERY, P_PIECE };
static int in_use;
static struct { GLuint copy, tex[LEVELS], fbo[LEVELS]; int w, h, lw[LEVELS], lh[LEVELS]; bool ok; } back;
static int view_w;
static Vert batch[BATCH];
static int nbatch, view_h, blend_mode;

static const char *const vs_src =
	"in vec2 a_pos; in vec2 a_uv; in vec4 a_col; in vec4 a_p; in float a_mode;\n"
	"uniform vec2 u_view; uniform float u_tilt, u_pivot; out vec2 v_uv; out vec4 v_col; out vec4 v_p; out float v_mode;\n"
	"void main() { v_uv = a_uv; v_col = a_col; v_p = a_p; v_mode = a_mode;\n"
	/* a surface leaning away from the eye: things shrink towards the top, and
	 * w keeps textures true across it (gfx_warp is the same sum) */
	"  float w = 1.0 + u_tilt * (u_pivot - a_pos.y) / u_view.y;\n"
	"  gl_Position = vec4((a_pos.x - 0.5 * u_view.x) * 2.0 / u_view.x, w - 2.0 * (u_pivot * w + a_pos.y - u_pivot) / u_view.y, 0.0, w); }\n";

/* Dark pages: luma is inverted while the colour difference is kept, so a blue
 * link stays blue and a red curve stays red, and black-on-white maps exactly
 * to the configured foreground and background. Texture alpha is a mask: zero
 * marks photos, which are left alone and only dimmed a little. */
static const char *const fs_src =
	"in vec2 v_uv; in vec4 v_col; in vec4 v_p; in float v_mode; out vec4 o;\n"
	"uniform sampler2D u_tex, u_back; uniform float u_dark, u_keep, u_lens; uniform vec2 u_screen; uniform vec3 u_paper, u_bg, u_fg;\n"
	"float box(vec2 p, vec2 b, float r) { vec2 q = abs(p) - b + r; return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r; }\n"
	"vec3 recolor(vec3 c, float mask) {\n"
	"  vec3 inv = clamp(c + 1.0 - 2.0 * dot(c, vec3(0.299, 0.587, 0.114)), 0.0, 1.0);\n"
	"  vec3 dark = mix(c * 0.88, u_bg + inv * (u_fg - u_bg), mask);\n"
	"  return mix(mix(c, c * u_paper, mask), dark, u_dark); }\n"
	/* Liquid glass: the page behind, seen through a slab with a rounded bevel.
	 * The bevel bends it as a lens does, most at the very edge, splitting the
	 * colours a little; the tint thickens where what is behind would swallow the
	 * text; and the light catches a hairline on two opposite shoulders. */
	"vec4 glass(vec2 p, vec2 b, float r, vec4 tint, float opacity) {\n"
	"  float d = box(p, b, r);\n"
	"  vec2 q = abs(p) - b + r;\n"
	"  vec2 n = sign(p) * (max(q.x, q.y) > 0.0 ? normalize(max(q, 0.0)) : (q.x > q.y ? vec2(1.0, 0.0) : vec2(0.0, 1.0)));\n"
	"  float bevel = max(min(u_lens * 1.3, min(b.x, b.y)), 1.0);\n"
	"  float t = 1.0 - clamp(-d / bevel, 0.0, 1.0);\n" /* 0 on the flat, 1 at the edge */
	"  float bend = 1.0 - sqrt(max(1.0 - t * t, 0.0));\n" /* the slope of a round bevel */
	"  vec2 uv = gl_FragCoord.xy / u_screen, off = vec2(-n.x, n.y) * bend * bevel * 1.5 / u_screen;\n"
	"  vec3 c = vec3(texture(u_back, uv + off * 1.08).r, texture(u_back, uv + off).g, texture(u_back, uv + off * 0.92).b);\n"
	"  float lum = dot(c, vec3(0.299, 0.587, 0.114));\n"
	"  c = clamp(mix(vec3(lum), c, 1.8), 0.0, 1.0);\n" /* vibrancy */
	"  float thick = tint.a;\n"
	"  if (thick < 0.8) thick += 0.42 * mix((1.0 - lum) * (1.0 - lum), lum * lum, u_dark);\n"
	"  c = mix(c, tint.rgb, thick);\n"
	"  float lit = abs(dot(n, vec2(-0.55, -0.835)));\n" /* top left, and through to bottom right */
	"  float edge = clamp(d + 1.8, 0.0, 1.0);\n"
	"  float strength = mix(1.0, 0.42, u_dark);\n"
	"  c += edge * (0.10 + 0.90 * lit * lit * lit) * strength;\n"
	"  c += t * t * t * (0.04 + 0.16 * lit * lit) * strength;\n"
	/* a hairline keeps the shape readable over a white page */
	"  c -= (1.0 - u_dark) * edge * (1.0 - lit) * 0.14;\n"
	"  float a = clamp(0.5 - d, 0.0, 1.0) * opacity;\n"
	"  return vec4(clamp(c, 0.0, 1.0), a); }\n"
	/* ---- the looks other than glass ----
	 * Built as a program of their own: a software renderer may work through
	 * every branch of a shader for every pixel, needed or not. */
	"#ifdef SCENERY\n"
	"float hash(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }\n"
	"float noise(vec2 p) { vec2 i = floor(p), f = fract(p); f = f * f * (3.0 - 2.0 * f);\n"
	"  return mix(mix(hash(i), hash(i + vec2(1.0, 0.0)), f.x), mix(hash(i + vec2(0.0, 1.0)), hash(i + vec2(1.0, 1.0)), f.x), f.y); }\n"
	/* where the light falls on the desk: a lamp up and to the left, or the
	 * moon through a window of four panes */
	"float lamp(vec2 t) { return exp(-2.2 * dot((t - vec2(0.2, 0.05)) * vec2(1.0, 0.8), (t - vec2(0.2, 0.05)) * vec2(1.0, 0.8))); }\n"
	"float moon(vec2 t) { vec2 q = vec2(t.x - 0.42 * t.y - 0.12, t.y - 0.08) / vec2(0.5, 0.8);\n"
	"  float in_ = smoothstep(0.0, 0.03, q.x) * smoothstep(0.0, 0.03, 1.0 - q.x) * smoothstep(0.0, 0.03, q.y) * smoothstep(0.0, 0.03, 1.0 - q.y);\n"
	"  float bars = smoothstep(0.012, 0.04, abs(q.x - 0.5)) * smoothstep(0.008, 0.028, abs(q.y - 0.46));\n"
	"  return in_ * bars; }\n"
	/* wood: long planks, their grain drawn out along them */
	"vec3 wood(vec2 p, float k) {\n"
	"  float plank = floor(p.y / (170.0 * k)); vec2 g = vec2(p.x / (240.0 * k) + hash(vec2(plank, 3.0)) * 7.0, p.y / (170.0 * k));\n"
	"  float warp = noise(g * vec2(2.0, 3.0)) * 2.5;\n"
	"  float ring = 0.5 + 0.5 * sin((g.y * 30.0 + warp * 3.5 + noise(g * vec2(1.0, 7.0)) * 3.0));\n"
	"  float fine = noise(p / (k * vec2(36.0, 1.6)));\n"
	"  vec3 c = mix(vec3(0.33, 0.21, 0.13), vec3(0.50, 0.34, 0.21), ring * 0.45 + fine * 0.55);\n"
	"  c *= 0.9 + 0.2 * hash(vec2(plank, 1.0));\n"
	"  c *= 1.0 - 0.45 * (1.0 - smoothstep(0.0, 2.0 * k, abs(fract(p.y / (170.0 * k)) * 170.0 * k - 1.0)));\n"
	"  return c; }\n"
	/* seigaiha: scales of concentric rings, each row overlapping the one behind */
	"float waves(vec2 p, float r) {\n"
	"  float row = floor(p.y / (r * 0.5));\n"
	"  for (float j = 2.0; j >= -1.0; j -= 1.0) {\n"
	"    float y = (row + j) * r * 0.5, shift = mod(row + j, 2.0) * r;\n"
	"    float x = (floor((p.x - shift) / (2.0 * r) + 0.5)) * 2.0 * r + shift;\n"
	"    float d = length(p - vec2(x, y));\n"
	"    if (d < r) return step(0.55, fract(d / r * 3.6)); }\n"
	"  return 0.0; }\n"
	"vec3 scene(vec2 p, vec2 size, float k, int kind) {\n"
	"  vec2 t = p / size; float grain = noise(p / (1.5 * k)) - 0.5;\n"
	"  if (kind == 1) {\n"
	"    vec3 w = wood(p, k);\n"
	"    vec3 day = w * (0.55 + 0.75 * lamp(t)) * mix(vec3(1.0), vec3(1.12, 1.0, 0.82), lamp(t));\n"
	"    vec3 night = w * vec3(0.24, 0.30, 0.48) + moon(t) * (w * 0.30 + vec3(0.04, 0.07, 0.15));\n"
	"    return mix(day, night, u_dark) + grain * 0.02; }\n"
	/* woodblock: washi, a sky that fades down from the top, waves, a sun or moon */
	"  vec3 paper = mix(vec3(0.91, 0.86, 0.74), vec3(0.075, 0.10, 0.18), u_dark);\n"
	"  vec3 ink = mix(vec3(0.13, 0.25, 0.43), vec3(0.45, 0.58, 0.76), u_dark);\n"
	"  vec3 c = mix(paper, ink, 0.55 * pow(clamp(1.0 - t.y * 3.0, 0.0, 1.0), 1.5));\n"
	"  float sea = smoothstep(0.5, 0.85, t.y);\n"
	"  c = mix(c, ink, waves(p, 34.0 * k) * sea * 0.5);\n"
	"  float disc = length(p - size * vec2(0.86, 0.17)) - min(size.x, size.y) * 0.085;\n"
	"  vec3 sun = mix(vec3(0.78, 0.26, 0.17), vec3(0.93, 0.90, 0.78), u_dark);\n"
	"  c = mix(c, sun, clamp(0.5 - disc, 0.0, 1.0) * 0.92);\n"
	"  return c + grain * 0.05 + (noise(p / (k * vec2(40.0, 2.0))) - 0.5) * 0.03; }\n"
	/* over the desk and what lies on it: the light has a colour and a shape */
	"vec4 light(vec2 p, vec2 size) {\n"
	"  vec2 t = p / size;\n"
	"  float l = lamp(t), m = moon(t);\n"
	"  vec4 day = vec4(mix(vec3(0.10, 0.05, 0.0), vec3(1.0, 0.72, 0.38), l), mix(0.22 * (1.0 - l), 0.09, l));\n"
	"  vec4 night = vec4(mix(vec3(0.0, 0.01, 0.05), vec3(0.45, 0.60, 1.0), m), mix(0.14, 0.055, m));\n"
	"  return mix(day, night, u_dark); }\n"
	/* a panel of hand-made paper with a woodblock's two ink rules */
	"vec4 washi(vec2 p, vec2 b, float r, vec4 col, float a) {\n"
	"  float d = box(p, b, r);\n"
	"  vec3 c = col.rgb + (noise(p * 0.7) - 0.5) * 0.06 + (noise(p * vec2(0.07, 0.5)) - 0.5) * 0.04;\n"
	"  vec3 ink = dot(col.rgb, vec3(0.333)) > 0.5 ? vec3(0.16, 0.12, 0.10) : vec3(0.82, 0.70, 0.46);\n"
	"  float wob = (noise(p * 0.11) - 0.5) * 0.9;\n"
	"  float line = clamp(1.6 - abs(d + 1.4 + wob), 0.0, 1.0) + 0.55 * clamp(1.0 - abs(d + 5.0 + wob), 0.0, 1.0);\n"
	"  c = mix(c, ink, clamp(line, 0.0, 1.0) * 0.85);\n"
	"  return vec4(c, clamp(0.5 - d, 0.0, 1.0) * a); }\n"
	/* the leaves of a book seen edge on: sheet upon sheet, none quite level
	 * with the next. side: the stack reaches right (1), left (-1) or down (0) */
	"vec4 leaves(vec2 p, vec2 size, float side, float u, vec3 paper) {\n"
	"  float deep = side == 0.0 ? size.y : size.x, run = side == 0.0 ? size.x : size.y;\n"
	"  float in_ = side > 0.5 ? p.x : side < -0.5 ? size.x - p.x : p.y, along = side == 0.0 ? p.x : p.y;\n"
	"  float t = in_ / deep;\n"
	"  float wander = (noise(vec2(along / (70.0 * u), side * 7.0 + 3.0)) - 0.5) * 1.6 * u;\n"
	"  float sheet = (in_ + wander) / (1.9 * u), which = floor(sheet), f = fract(sheet);\n"
	"  float end = (hash(vec2(which, side + 4.0)) * 3.2 + noise(vec2(along, which) / (6.0 * u)) * 1.2) * u;\n"
	"  if (along < end || run - along < end) return vec4(0.0);\n"
	"  float ragged = deep - (noise(vec2(along / (11.0 * u), side * 3.0)) * 2.6 + hash(vec2(floor(along / (3.0 * u)), side)) * 0.8) * u;\n"
	"  if (in_ > ragged) return vec4(0.0);\n"
	"  float tone = 0.80 + 0.28 * hash(vec2(which, 11.0 + side)) + 0.10 * (noise(vec2(along / (30.0 * u), which)) - 0.5);\n"
	"  vec3 c = paper * tone * (1.0 - 0.30 * smoothstep(0.45, 0.0, f) * (0.4 + 0.6 * hash(vec2(which, 2.0))));\n"
	"  c *= 1.0 - 0.34 * t * t;\n" /* the block is rounded */
	"  c *= 1.0 - 0.22 * exp(-in_ / (2.5 * u));\n" /* the top page shades them */
	"  c *= mix(vec3(1.0), vec3(1.0, 0.93, 0.78), noise(vec2(along / (90.0 * u), in_ / (8.0 * u))));\n"
	"  return vec4(c, 1.0); }\n"
	/* what years do to a page, to be multiplied over it: grain and mottle,
	 * browned margins, foxing, and the bend of the paper into the spine */
	"vec3 aged(vec2 p, vec2 size, float u, float spine, float seed) {\n"
	"  vec2 at = p / u + seed * vec2(131.0, 71.0);\n"
	"  vec3 c = vec3(0.985, 0.958, 0.895);\n"
	"  c *= 0.955 + 0.05 * noise(at / 1.3) + 0.03 * noise(at * vec2(0.6, 0.07));\n"
	"  c *= 0.95 + 0.07 * noise(at / 75.0) + 0.03 * noise(at / 17.0);\n"
	"  float e = min(min(p.x, size.x - p.x), min(p.y, size.y - p.y)) / u;\n"
	"  float old = smoothstep(16.0 + 30.0 * noise(at / 34.0), 0.0, e);\n"
	"  c *= mix(vec3(1.0), vec3(0.87, 0.77, 0.56), old * (0.32 + 0.34 * noise(at / 9.0)));\n"
	"  vec2 cell = floor(at / 46.0), in_ = fract(at / 46.0) * 46.0;\n"
	"  if (hash(cell) > 0.86) {\n"
	"    vec2 mid = 8.0 + 30.0 * vec2(hash(cell + 1.7), hash(cell + 9.2));\n"
	"    float r = 0.7 + 3.0 * pow(hash(cell + 4.1), 3.0), d = length(in_ - mid) + (noise(at / 1.7) - 0.5) * 2.0;\n"
	"    c *= mix(vec3(1.0), vec3(0.72, 0.54, 0.36), 0.55 * smoothstep(r, r * 0.3, d)); }\n"
	"  float t = (spine < 0.0 ? p.x : size.x - p.x) / size.x;\n"
	"  c *= 1.0 - 0.36 * exp(-t * 26.0) - 0.13 * exp(-t * 6.0);\n"
	"  c *= 1.0 - 0.05 * smoothstep(0.55, 1.0, t);\n" /* and falls away at the far side */
	"  c *= 1.0 + 0.035 * exp(-pow((t - 0.17) * 9.0, 2.0));\n"
	"  return clamp(c, 0.0, 1.0); }\n"
	"#endif\n"
	/* dual Kawase blur, one step down or up the chain */
	"vec4 down(vec2 t) { return (texture(u_tex, v_uv) * 4.0 + texture(u_tex, v_uv - t) + texture(u_tex, v_uv + t)\n"
	"  + texture(u_tex, v_uv + vec2(t.x, -t.y)) + texture(u_tex, v_uv - vec2(t.x, -t.y))) / 8.0; }\n"
	"vec4 up(vec2 t) { return (texture(u_tex, v_uv + vec2(-t.x * 2.0, 0.0)) + texture(u_tex, v_uv + vec2(t.x * 2.0, 0.0))\n"
	"  + texture(u_tex, v_uv + vec2(0.0, -t.y * 2.0)) + texture(u_tex, v_uv + vec2(0.0, t.y * 2.0))\n"
	"  + 2.0 * (texture(u_tex, v_uv - t) + texture(u_tex, v_uv + t) + texture(u_tex, v_uv + vec2(t.x, -t.y)) + texture(u_tex, v_uv - vec2(t.x, -t.y)))) / 12.0; }\n"
	"void main() { int m = int(v_mode + 0.5); vec4 c = v_col;\n"
	"#ifdef SCENERY\n"
	"  if (m == 10) c = vec4(scene(v_uv, v_p.xy, v_p.z, int(v_p.w + 0.5)), 1.0);\n"
	"  else if (m == 11) c = light(v_uv, v_p.xy);\n"
	"  else if (m == 14) c = leaves(v_uv, v_p.xy, v_p.z, v_p.w, v_col.rgb);\n"
	"  else if (m == 15) c = vec4(mix(aged(v_uv, v_p.xy, abs(v_p.z), sign(v_p.z), v_p.w), vec3(1.0), 0.45 * u_dark), 1.0);\n"
	"  else c = washi(v_uv, v_p.xy, v_p.z, v_col, v_p.w);\n"
	"#elif defined(PIECE)\n"
	"  c = vec4(texture(u_tex, v_uv).rgb * v_col.rgb, v_col.a);\n"
	"#else\n"
	"  if (m == 0) { if (v_p.z >= 0.0) c.a *= clamp(0.5 - box(v_uv, v_p.xy, v_p.z), 0.0, 1.0); }\n"
	"  else if (m == 1) c.a *= texture(u_tex, v_uv).r;\n"
	"  else if (m == 2) { vec4 t = texture(u_tex, min(v_uv, v_p.xy)); c = vec4(recolor(t.rgb, max(t.a, 1.0 - u_keep)), c.a); }\n"
	"  else if (m == 3) c = vec4(recolor(vec3(1.0), 1.0), c.a);\n"
	"  else if (m == 4) { float d = box(v_uv, v_p.xy, v_p.z); c.a *= clamp(0.5 - d, 0.0, 1.0) * clamp(0.5 + d + v_p.w, 0.0, 1.0); }\n"
	"  else if (m == 6) c = glass(v_uv, v_p.xy, v_p.z, v_col, v_p.w);\n"
	"  else if (m == 7) c = vec4(down(v_p.xy).rgb, 1.0);\n"
	"  else if (m == 8) c = vec4(up(v_p.xy).rgb, 1.0);\n"
	"  else if (m == 9) { vec4 t = texture(u_tex, v_uv); c = vec4(t.rgb / max(t.a, 0.001), t.a * v_col.a); }\n"
	"  else { float d = box(v_uv, v_p.xy, v_p.z) / v_p.w; float s = clamp(0.5 - 0.5 * d, 0.0, 1.0); c.a *= s * s * (3.0 - 2.0 * s); }\n"
	"#endif\n"
	"  o = vec4(c.rgb * c.a, c.a); }\n";

/* ---- embedded fonts and the glyph atlas ---- */
#ifndef ASSET_DIR
#define ASSET_DIR "assets"
#endif
#ifdef __APPLE__
#define EMBED(sym, path) __asm__(".const_data\n.globl _" #sym "\n_" #sym ":\n.incbin \"" path "\"\n.globl _" #sym "_end\n_" #sym "_end:\n.byte 0\n.text\n")
#elif defined(_WIN32)
#define EMBED(sym, path) __asm__(".section .rdata,\"dr\"\n.globl " #sym "\n" #sym ":\n.incbin \"" path "\"\n.globl " #sym "_end\n" #sym "_end:\n.byte 0\n.text\n")
#else
#define EMBED(sym, path) __asm__(".pushsection .rodata\n.globl " #sym "\n" #sym ":\n.incbin \"" path "\"\n.globl " #sym "_end\n" #sym "_end:\n.byte 0\n.popsection\n")
#endif
EMBED(font_regular, ASSET_DIR "/Inter-Regular.ttf");
EMBED(font_bold, ASSET_DIR "/Inter-SemiBold.ttf");
EMBED(logo_svg, ASSET_DIR "/../data/pagemoth.svg");
EMBED(mw_light, ASSET_DIR "/Merriam-Webster-light.png");
EMBED(mw_dark, ASSET_DIR "/Merriam-Webster-dark.png");
extern const unsigned char mw_light[], mw_light_end[], mw_dark[], mw_dark_end[];
extern const unsigned char logo_svg[], logo_svg_end[];
extern const unsigned char font_regular[], font_regular_end[], font_bold[], font_bold_end[];

#define ATLAS 1024
#define GSLOTS 4096
#define CSLOTS 4096
typedef struct { bool used; fz_font *font; int gid; float adv; int slot; uint32_t cp; } CharInfo;
typedef struct { bool used; fz_font *font; int gid, size4, phase; int16_t x, y, w, h, ox, oy; } Glyph;
static fz_context *fctx;
static fz_font *fonts[2];
static CharInfo chars[CSLOTS];
static Glyph glyphs[GSLOTS];
static int nchars, nglyphs, shelf_x, shelf_y, shelf_h;

static void flush(void)
{
	if (!nbatch) return;
	gl.BufferData(GL_ARRAY_BUFFER, (GLsizeiptr)((size_t)nbatch * sizeof *batch), batch, GL_STREAM_DRAW);
	gl.DrawArrays(GL_TRIANGLES, 0, nbatch);
	nbatch = 0;
}

static void bind(GLuint tex)
{
	if (tex == bound) return;
	flush();
	gl.BindTexture(GL_TEXTURE_2D, tex);
	bound = tex;
}

static float tilt, pivot;
static GLint u_tilt[3], u_pivot[3];

static void send_tilt(void)
{
	gl.Uniform1f(u_tilt[in_use], tilt);
	gl.Uniform1f(u_pivot[in_use], pivot);
}

/* What is drawn from here on lies on a surface leaning away from the eye, the
 * line at `at` staying its size. 0: flat again. */
void gfx_tilt(float by, float at)
{
	flush();
	tilt = by; pivot = at;
	send_tilt();
}

/* Where a point of the flat picture is seen when tilted, and back. */
void gfx_warp(float by, float at, float *x, float *y)
{
	float w = 1 + by * (at - *y) / (float)view_h;
	if (w < .1f) return;
	*x = (float)view_w / 2 + (*x - (float)view_w / 2) / w;
	*y = at + (*y - at) / w;
}

void gfx_unwarp(float by, float at, float *x, float *y)
{
	float d = *y - at, k = 1 + by * d / (float)view_h;
	if (k < .1f) return;
	*x = (float)view_w / 2 + (*x - (float)view_w / 2) / k;
	*y = at + d / k;
}

/* Switches programs, carrying over what each is told per frame. */
static void use(int want)
{
	if (want == in_use) return;
	flush();
	in_use = want;
	gl.UseProgram(want == P_SCENERY ? scenery : want == P_PIECE ? piece : prog);
	gl.Uniform2f(want == P_SCENERY ? sc.view : want == P_PIECE ? piece_view : u_view, (float)view_w, (float)view_h);
	send_tilt();
	if (want == P_PIECE) return;
	gl.Uniform2f(want == P_SCENERY ? sc.screen : u_screen, (float)view_w, (float)view_h);
	gl.Uniform1f(want == P_SCENERY ? sc.dark : u_dark, frame_dark);
}

static void quad(Rect r, float u0, float v0, float u1, float v1, Color c, const float p[4], int mode)
{
	use(mode == M_SCENE || mode == M_LIGHT || mode == M_WASHI || mode == M_LEAVES || mode == M_AGED ? P_SCENERY : P_MAIN);
	if (nbatch + 6 > BATCH) flush();
	Vert a = {.c = {(uint8_t)(c >> 24), (uint8_t)(c >> 16), (uint8_t)(c >> 8), (uint8_t)c}, .mode = (float)mode};
	memcpy(a.p, p, sizeof a.p);
	Vert q[4] = {a, a, a, a};
	q[0].x = q[2].x = r.x0; q[1].x = q[3].x = r.x1;
	q[0].y = q[1].y = r.y0; q[2].y = q[3].y = r.y1;
	q[0].u = q[2].u = u0; q[1].u = q[3].u = u1;
	q[0].v = q[1].v = v0; q[2].v = q[3].v = v1;
	static const int order[6] = {0, 1, 2, 2, 1, 3};
	for (int i = 0; i < 6; i++) batch[nbatch++] = q[order[i]];
}

static GLuint shader(GLenum type, const char *head, const char *which, const char *src, const char **error)
{
	static char log[512];
	const char *parts[3] = {head, which, src};
	GLuint s = gl.CreateShader(type);
	gl.ShaderSource(s, 3, parts, NULL);
	gl.CompileShader(s);
	GLint ok = 0;
	gl.GetShaderiv(s, GL_COMPILE_STATUS, &ok);
	if (!ok) { gl.GetShaderInfoLog(s, sizeof log, NULL, log); *error = log; }
	return s;
}

static GLuint program(const char *head, const char *which, const char **error)
{
	GLuint vs = shader(GL_VERTEX_SHADER, head, which, vs_src, error), fs = shader(GL_FRAGMENT_SHADER, head, which, fs_src, error);
	if (*error) return 0;
	GLuint p = gl.CreateProgram();
	gl.AttachShader(p, vs);
	gl.AttachShader(p, fs);
	static const char *const attrs[] = {"a_pos", "a_uv", "a_col", "a_p", "a_mode"};
	for (int i = 0; i < 5; i++) gl.BindAttribLocation(p, (GLuint)i, attrs[i]);
	gl.LinkProgram(p);
	GLint ok = 0;
	gl.GetProgramiv(p, GL_LINK_STATUS, &ok);
	if (!ok) *error = "shader link failed";
	return p;
}

bool gfx_init(SDL_Window *win, fz_context *ctx, const char **error)
{
	glctx = SDL_GL_CreateContext(win);
	if (!glctx) { *error = SDL_GetError(); return false; }
	bool missing = false;
#define F(n) gl.n = (__typeof__(&gl##n))SDL_GL_GetProcAddress("gl" #n); missing |= !gl.n;
	GL_FUNCS(F)
#undef F
#define F(t, n) gl.n = (t)SDL_GL_GetProcAddress("gl" #n); missing |= !gl.n;
	GL_EXTS(F)
#undef F
	if (missing) { *error = "this system's OpenGL is too old (need OpenGL 3.3 or OpenGL ES 3.0)"; return false; }
	if (!SDL_GL_SetSwapInterval(-1)) SDL_GL_SetSwapInterval(1);

	int profile = 0;
	SDL_GL_GetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, &profile);
	const char *head = profile & SDL_GL_CONTEXT_PROFILE_ES
		? "#version 300 es\nprecision highp float; precision highp int;\n" : "#version 330 core\n";
	*error = NULL;
	prog = program(head, "", error);
	scenery = *error ? 0 : program(head, "#define SCENERY\n", error);
	piece = *error ? 0 : program(head, "#define PIECE\n", error);
	if (*error) return false;
	sc.view = gl.GetUniformLocation(scenery, "u_view");
	sc.dark = gl.GetUniformLocation(scenery, "u_dark");
	sc.screen = gl.GetUniformLocation(scenery, "u_screen");
	piece_view = gl.GetUniformLocation(piece, "u_view");
	gl.UseProgram(prog);
	gl.Uniform1i(gl.GetUniformLocation(prog, "u_tex"), 0);
	u_view = gl.GetUniformLocation(prog, "u_view");
	u_dark = gl.GetUniformLocation(prog, "u_dark");
	u_keep = gl.GetUniformLocation(prog, "u_keep");
	u_paper = gl.GetUniformLocation(prog, "u_paper");
	u_bg = gl.GetUniformLocation(prog, "u_bg");
	u_fg = gl.GetUniformLocation(prog, "u_fg");
	u_screen = gl.GetUniformLocation(prog, "u_screen");
	u_lens = gl.GetUniformLocation(prog, "u_lens");
	gl.Uniform1i(gl.GetUniformLocation(prog, "u_back"), 1);
	const GLuint programs[3] = {prog, scenery, piece}; /* P_MAIN, P_SCENERY, P_PIECE */
	for (int i = 0; i < 3; i++) {
		u_tilt[i] = gl.GetUniformLocation(programs[i], "u_tilt");
		u_pivot[i] = gl.GetUniformLocation(programs[i], "u_pivot");
	}

	gl.GenVertexArrays(1, &vao);
	gl.BindVertexArray(vao);
	gl.GenBuffers(1, &vbo);
	gl.BindBuffer(GL_ARRAY_BUFFER, vbo);
	static const struct { int n; GLenum type; size_t off; } layout[] = {
		{2, GL_FLOAT, offsetof(Vert, x)}, {2, GL_FLOAT, offsetof(Vert, u)}, {4, GL_UNSIGNED_BYTE, offsetof(Vert, c)},
		{4, GL_FLOAT, offsetof(Vert, p)}, {1, GL_FLOAT, offsetof(Vert, mode)}};
	for (int i = 0; i < COUNT(layout); i++) {
		gl.EnableVertexAttribArray((GLuint)i);
		gl.VertexAttribPointer((GLuint)i, layout[i].n, layout[i].type, layout[i].type == GL_UNSIGNED_BYTE, sizeof(Vert), (void *)layout[i].off);
	}
	gl.PixelStorei(GL_UNPACK_ALIGNMENT, 1);
	gl.Enable(GL_BLEND);
	gl.BlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);

	gl.GenTextures(1, &atlas);
	bind(atlas);
	gl.TexImage2D(GL_TEXTURE_2D, 0, GL_R8, ATLAS, ATLAS, 0, GL_RED, GL_UNSIGNED_BYTE, NULL);
	gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

	fctx = ctx;
	fz_try(ctx) {
		fonts[0] = fz_new_font_from_memory(ctx, "Inter", font_regular, (int)(font_regular_end - font_regular), 0, 0);
		fonts[1] = fz_new_font_from_memory(ctx, "Inter SemiBold", font_bold, (int)(font_bold_end - font_bold), 0, 0);
	}
	fz_catch(ctx) { fz_ignore_error(ctx); *error = "cannot load the interface font"; return false; }
	return true;
}

static GLuint target_tex(int w, int h)
{
	GLuint t;
	gl.GenTextures(1, &t);
	gl.BindTexture(GL_TEXTURE_2D, t);
	gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
	gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	return t;
}

static void backdrop_free(void)
{
	if (!back.w) return;
	gl.DeleteFramebuffers(LEVELS, back.fbo);
	gl.DeleteTextures(LEVELS, back.tex);
	gl.DeleteTextures(1, &back.copy);
	back.w = back.h = 0;
}

static void backdrop_resize(int w, int h)
{
	if (back.w == w && back.h == h) return;
	backdrop_free();
	back.w = w; back.h = h;
	back.ok = true;
	back.copy = target_tex(w, h);
	gl.GenFramebuffers(LEVELS, back.fbo);
	for (int i = 0; i < LEVELS; i++) {
		back.lw[i] = MAX(1, w >> (i + 1)); back.lh[i] = MAX(1, h >> (i + 1));
		back.tex[i] = target_tex(back.lw[i], back.lh[i]);
		gl.BindFramebuffer(GL_FRAMEBUFFER, back.fbo[i]);
		gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, back.tex[i], 0);
		back.ok &= gl.CheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
	}
	gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
	gl.BindTexture(GL_TEXTURE_2D, 0);
	bound = 0;
}

static void blur_pass(GLuint src, int sw, int sh, int dst, int mode)
{
	bind(src);
	gl.BindFramebuffer(GL_FRAMEBUFFER, back.fbo[dst]);
	gl.Viewport(0, 0, back.lw[dst], back.lh[dst]);
	gl.Uniform2f(u_view, (float)back.lw[dst], (float)back.lh[dst]);
	float p[4] = {.5f / (float)sw, .5f / (float)sh, 0, 0};
	quad((Rect){0, 0, (float)back.lw[dst], (float)back.lh[dst]}, 0, 1, 1, 0, 0xffffffff, p, mode);
	flush();
}

void gfx_backdrop(float lens, int levels)
{
	flush();
	use(P_MAIN);
	backdrop_resize(view_w, view_h);
	gl.Uniform1f(u_lens, lens);
	if (!back.ok) return;
	gl.Disable(GL_SCISSOR_TEST);
	gl.ActiveTexture(GL_TEXTURE1);
	gl.BindTexture(GL_TEXTURE_2D, 0); /* never sample what is being drawn into */
	gl.ActiveTexture(GL_TEXTURE0);
	bind(back.copy);
	gl.CopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, view_w, view_h);
	blur_pass(back.copy, view_w, view_h, 0, M_DOWN);
	levels = CLAMP(levels, 1, LEVELS);
	for (int i = 1; i < levels; i++) blur_pass(back.tex[i - 1], back.lw[i - 1], back.lh[i - 1], i, M_DOWN);
	for (int i = levels - 1; i > 0; i--) blur_pass(back.tex[i], back.lw[i], back.lh[i], i - 1, M_UP);
	gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
	gl.Viewport(0, 0, view_w, view_h);
	gl.Uniform2f(u_view, (float)view_w, (float)view_h);
	gl.ActiveTexture(GL_TEXTURE1);
	gl.BindTexture(GL_TEXTURE_2D, back.tex[0]);
	gl.ActiveTexture(GL_TEXTURE0);
}

void gfx_glass(Rect r, float radius, Color tint, float opacity)
{
	float hw = (r.x1 - r.x0) / 2, hh = (r.y1 - r.y0) / 2;
	if (hw <= 0 || hh <= 0 || opacity <= 0) return;
	if (!back.ok) { gfx_rect(r, radius, with_alpha(tint | 0xff, .96f * opacity)); return; }
	float p[4] = {hw, hh, MIN(radius, MIN(hw, hh)), MIN(opacity, 1.f)};
	quad(rect_grow(r, 1), -hw - 1, -hh - 1, hw + 1, hh + 1, tint, p, M_GLASS);
}

void gfx_line(float x0, float y0, float x1, float y1, float width, Color c)
{
	use(P_MAIN);
	if (nbatch + 6 > BATCH) flush();
	float dx = x1 - x0, dy = y1 - y0, len = hypotf(dx, dy), h = width / 2;
	float ux = len > 0 ? dx / len : 1, uy = len > 0 ? dy / len : 0;
	float hl = len / 2 + h, hw = h, cx = (x0 + x1) / 2, cy = (y0 + y1) / 2;
	Vert a = {.c = {(uint8_t)(c >> 24), (uint8_t)(c >> 16), (uint8_t)(c >> 8), (uint8_t)c}, .p = {hl, hw, h, 0}, .mode = M_FILL};
	Vert q[4] = {a, a, a, a};
	for (int i = 0; i < 4; i++) {
		float u = (i & 1 ? 1 : -1) * (hl + 1), v = (i & 2 ? 1 : -1) * (hw + 1);
		q[i].u = u; q[i].v = v;
		q[i].x = cx + ux * u - uy * v; q[i].y = cy + uy * u + ux * v;
	}
	static const int order[6] = {0, 1, 2, 2, 1, 3};
	for (int i = 0; i < 6; i++) batch[nbatch++] = q[order[i]];
}

void gfx_light(int w, int h)
{
	quad((Rect){0, 0, (float)w, (float)h}, 0, 0, (float)w, (float)h, 0xffffffff, (float[4]){(float)w, (float)h, 0, 0}, M_LIGHT);
}

void gfx_leaves(Rect r, int side, Color paper)
{
	float w = r.x1 - r.x0, h = r.y1 - r.y0;
	if (w > 0 && h > 0) quad(r, 0, 0, w, h, paper, (float[4]){w, h, (float)side, dpi}, M_LEAVES);
}

void gfx_aged(Rect r, int spine, int page)
{
	float w = r.x1 - r.x0, h = r.y1 - r.y0;
	if (w > 0 && h > 0) quad(r, 0, 0, w, h, 0xffffffff, (float[4]){w, h, dpi * (spine < 0 ? -1.f : 1.f), (float)(page % 89)}, M_AGED);
}

void gfx_washi(Rect r, float radius, Color paper, float opacity)
{
	float hw = (r.x1 - r.x0) / 2, hh = (r.y1 - r.y0) / 2;
	if (hw <= 0 || hh <= 0 || opacity <= 0) return;
	float p[4] = {hw, hh, MIN(radius, MIN(hw, hh)), MIN(opacity, 1.f)};
	quad(rect_grow(r, 1), -hw - 1, -hh - 1, hw + 1, hh + 1, paper, p, M_WASHI);
}

/* What has been drawn so far this frame, kept as a picture. */
void gfx_snapshot(unsigned *tex, int *tw, int *th)
{
	flush();
	if (!*tex || *tw != view_w || *th != view_h) {
		if (*tex) gfx_tex_free(*tex);
		*tex = gfx_tex_new(view_w, view_h);
		*tw = view_w; *th = view_h;
	}
	bind(*tex);
	gl.CopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, view_w, view_h);
}

/* A piece of a snapshot: `from` is where it was on screen, xy the four corners
 * it now has (top left, top right, bottom left, bottom right), shade how lit. */
void gfx_piece(unsigned tex, Rect from, const float xy[8], float shade_left, float shade_right)
{
	use(P_PIECE);
	bind(tex);
	if (nbatch + 6 > BATCH) flush();
	Vert q[4];
	for (int i = 0; i < 4; i++) {
		float s = CLAMP(i & 1 ? shade_right : shade_left, 0.f, 1.f);
		uint8_t k = (uint8_t)(s * 255);
		q[i] = (Vert){.x = xy[2 * i], .y = xy[2 * i + 1], .u = (i & 1 ? from.x1 : from.x0) / (float)view_w,
			.v = 1 - (i & 2 ? from.y1 : from.y0) / (float)view_h, .c = {k, k, k, 255}, .mode = M_SNAP};
	}
	static const int order[6] = {0, 1, 2, 2, 1, 3};
	for (int i = 0; i < 6; i++) batch[nbatch++] = q[order[i]];
}

/* The backdrop only changes with the window, the style and the theme, so it is
 * painted once and kept. It must be the first thing drawn in a frame. */
static struct { unsigned tex, fbo; int w, h, tw, th, kind; float dark, by; } kept;

/* A leaning backdrop is painted larger than the window, so that its far end
 * still reaches the corners. */
void gfx_scene(int kind, int w, int h, float by, float at)
{
	Rect all = {0, 0, (float)w, (float)h};
	float xy[8] = {0, 0, (float)w, 0, 0, (float)h, (float)w, (float)h};
	if (!(kept.tex && kept.kind == kind && kept.w == w && kept.h == h && kept.dark == frame_dark && kept.by == by)) {
		flush();
		if (!kept.tex || kept.tw != view_w || kept.th != view_h) {
			if (kept.tex) gfx_tex_free(kept.tex);
			kept.tex = gfx_tex_new(view_w, view_h);
			kept.tw = view_w; kept.th = view_h;
		}
		if (!kept.fbo) gl.GenFramebuffers(1, &kept.fbo);
		gl.BindFramebuffer(GL_FRAMEBUFFER, kept.fbo);
		gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, kept.tex, 0);
		bool own = gl.CheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
		if (!own) gl.BindFramebuffer(GL_FRAMEBUFFER, 0); /* then it is painted anew each time */
		gfx_tilt(by, at);
		float x = by > 0 ? (float)w * .25f : 0, y = by > 0 ? (float)h * .35f : 0;
		quad((Rect){-x, -y, (float)w + x, (float)h + y}, -x, -y, (float)w + x, (float)h + y, 0xffffffff, (float[4]){(float)w, (float)h, dpi, (float)kind}, M_SCENE);
		gfx_tilt(0, 0);
		if (!own) { kept.w = 0; return; }
		flush();
		gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
		kept.kind = kind; kept.w = w; kept.h = h; kept.dark = frame_dark;
		kept.by = by;
	}
	gfx_piece(kept.tex, all, xy, 1, 1);
}

void gfx_read(uint8_t *rgba)
{
	flush();
	gl.ReadPixels(0, 0, view_w, view_h, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
}

void gfx_quit(void)
{
	if (glctx) backdrop_free();
	if (glctx && kept.fbo) gl.DeleteFramebuffers(1, &kept.fbo);
	if (fctx) for (int i = 0; i < 2; i++) fz_drop_font(fctx, fonts[i]);
	if (glctx) SDL_GL_DestroyContext(glctx);
	glctx = NULL;
}

static void uniform_rgb(GLint u, Color c)
{
	gl.Uniform3f(u, (float)(c >> 24) / 255, (float)(c >> 16 & 255) / 255, (float)(c >> 8 & 255) / 255);
}

void gfx_begin(int w, int h, Color clear, float dark, bool keep, Color paper, Color bg, Color fg)
{
	use(P_MAIN);
	view_h = h; view_w = w;
	tilt = pivot = 0;
	send_tilt();
	frame_dark = dark;
	gl.Viewport(0, 0, w, h);
	gl.Uniform2f(u_screen, (float)w, (float)h);
	gl.Disable(GL_SCISSOR_TEST);
	gl.ClearColor((float)(clear >> 24) / 255, (float)(clear >> 16 & 255) / 255, (float)(clear >> 8 & 255) / 255, 1);
	gl.Clear(GL_COLOR_BUFFER_BIT);
	gl.Uniform2f(u_view, (float)w, (float)h);
	gl.Uniform1f(u_dark, dark);
	gl.Uniform1f(u_keep, keep);
	uniform_rgb(u_paper, paper);
	uniform_rgb(u_bg, bg);
	uniform_rgb(u_fg, fg);
}

void gfx_end(void) { flush(); }

void gfx_blend(int mode)
{
	if (mode == blend_mode) return;
	flush();
	blend_mode = mode;
	if (mode == BLEND_MULTIPLY) gl.BlendFunc(GL_DST_COLOR, GL_ONE_MINUS_SRC_ALPHA);
	else if (mode == BLEND_SCREEN) gl.BlendFunc(GL_ONE_MINUS_DST_COLOR, GL_ONE);
	else gl.BlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
}

void gfx_clip(const Rect *r)
{
	flush();
	if (!r) { gl.Disable(GL_SCISSOR_TEST); return; }
	int x0 = (int)r->x0, y0 = (int)r->y0, x1 = (int)ceilf(r->x1), y1 = (int)ceilf(r->y1);
	gl.Enable(GL_SCISSOR_TEST);
	gl.Scissor(x0, view_h - y1, MAX(x1 - x0, 0), MAX(y1 - y0, 0));
}

static void shape(Rect r, float radius, float param, float grow, Color c, int mode)
{
	float hw = (r.x1 - r.x0) / 2, hh = (r.y1 - r.y0) / 2;
	if (hw <= 0 || hh <= 0) return;
	float p[4] = {hw, hh, MIN(radius, MIN(hw, hh)), param};
	quad(rect_grow(r, grow), -hw - grow, -hh - grow, hw + grow, hh + grow, c, p, mode);
}

void gfx_rect(Rect r, float radius, Color c)
{
	if (radius > 0) { shape(r, radius, 0, 1, c, M_FILL); return; }
	quad(r, 0, 0, 0, 0, c, (float[4]){0, 0, -1, 0}, M_FILL);
}
void gfx_border(Rect r, float radius, float width, Color c) { shape(r, radius, width, 1, c, M_BORDER); }
void gfx_shadow(Rect r, float radius, float blur, Color c) { shape(r, radius, blur, blur, c, M_SHADOW); }

void gfx_paper(Rect r, float alpha)
{
	quad(r, 0, 0, 0, 0, with_alpha(0xffffffff, alpha), (float[4]){0}, M_PAPER);
}

void gfx_page_tex(unsigned tex, Rect r, float u1, float v1, int rot, float alpha)
{
	bind(tex);
	float p[4] = {u1 < 1 ? u1 - .5f / TILE : 1, v1 < 1 ? v1 - .5f / TILE : 1, 0, 0};
	quad(r, 0, 0, u1, v1, with_alpha(0xffffffff, alpha), p, M_PAGE);
	for (Vert *v = batch + nbatch - 6; rot && v < batch + nbatch; v++) {
		float u = v->u, w = v->v;
		if (rot == 1) { v->u = w; v->v = 1 - u; }
		else if (rot == 2) { v->u = 1 - u; v->v = 1 - w; }
		else { v->u = 1 - w; v->v = u; }
	}
}

unsigned gfx_tex_new(int w, int h)
{
	GLuint t;
	gl.GenTextures(1, &t);
	bind(t);
	gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
	gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	return t;
}

void gfx_tex_upload(unsigned tex, int w, int h, const uint8_t *rgba)
{
	bind(tex);
	gl.TexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
}

void gfx_tex_free(unsigned tex)
{
	if (!tex) return;
	if (bound == tex) { flush(); bound = 0; }
	gl.DeleteTextures(1, &tex);
}

static CharInfo *char_info(int font, uint32_t cp)
{
	uint32_t h = (cp * 2654435761u ^ (uint32_t)font * 97) % CSLOTS;
	while (chars[h].used && (chars[h].cp != cp || chars[h].slot != font)) h = (h + 1) % CSLOTS;
	CharInfo *c = &chars[h];
	if (c->used) return c;
	if (nchars > CSLOTS * 3 / 4) { memset(chars, 0, sizeof chars); nchars = 0; return char_info(font, cp); }
	nchars++;
	*c = (CharInfo){.used = true, .cp = cp, .slot = font, .font = fonts[font]};
	fz_try(fctx) {
		c->gid = fz_encode_character(fctx, fonts[font], (int)cp);
		if (c->gid <= 0) {
			fz_font *alt = fonts[font];
			c->gid = fz_encode_character_with_fallback(fctx, fonts[font], (int)cp, 0, 0, &alt);
			c->font = alt; /* owned by MuPDF's font cache */
		}
		c->adv = fz_advance_glyph(fctx, c->font, c->gid, 0);
	}
	fz_catch(fctx) { fz_ignore_error(fctx); c->gid = 0; c->adv = .5f; }
	return c;
}

static Glyph *glyph(const CharInfo *ci, int size4, int phase)
{
	uint32_t h = (uint32_t)((uintptr_t)ci->font >> 4) * 31 + (uint32_t)ci->gid * 2654435761u + (uint32_t)size4 * 7919 + (uint32_t)phase * 104729;
	for (h %= GSLOTS; glyphs[h].used; h = (h + 1) % GSLOTS) {
		Glyph *g = &glyphs[h];
		if (g->font == ci->font && g->gid == ci->gid && g->size4 == size4 && g->phase == phase) return g;
	}
	fz_pixmap *pix = NULL;
	fz_matrix m = {size4 / 4.f, 0, 0, -size4 / 4.f, phase / 4.f, 0};
	fz_var(pix);
	fz_try(fctx) pix = fz_render_glyph_pixmap(fctx, ci->font, ci->gid, &m, NULL, 8);
	fz_catch(fctx) fz_ignore_error(fctx);
	int w = pix ? pix->w : 0, ht = pix ? pix->h : 0;
	if (w > ATLAS - 2 || ht > ATLAS - 2) w = ht = 0;
	if (shelf_x + w + 1 > ATLAS) { shelf_x = 0; shelf_y += shelf_h + 1; shelf_h = 0; }
	if (shelf_y + ht + 1 > ATLAS || nglyphs > GSLOTS * 3 / 4) { /* full: start over */
		flush();
		memset(glyphs, 0, sizeof glyphs);
		nglyphs = shelf_x = shelf_y = shelf_h = 0;
		fz_drop_pixmap(fctx, pix);
		return glyph(ci, size4, phase);
	}
	Glyph *g = &glyphs[h];
	nglyphs++;
	*g = (Glyph){true, ci->font, ci->gid, size4, phase, (int16_t)shelf_x, (int16_t)shelf_y, (int16_t)w, (int16_t)ht,
		(int16_t)(pix ? pix->x : 0), (int16_t)(pix ? pix->y : 0)};
	if (w && ht) {
		uint8_t *px = xcalloc((size_t)(w * ht), 1);
		for (int y = 0; y < ht; y++)
			for (int x = 0; x < w; x++) px[y * w + x] = pix->samples[y * pix->stride + x * pix->n + pix->n - 1];
		bind(atlas);
		flush();
		gl.TexSubImage2D(GL_TEXTURE_2D, 0, shelf_x, shelf_y, w, ht, GL_RED, GL_UNSIGNED_BYTE, px);
		free(px);
		shelf_x += w + 1;
		shelf_h = MAX(shelf_h, ht);
	}
	fz_drop_pixmap(fctx, pix);
	return g;
}

float gfx_text_hl(int font, float size, float x, float y, Color c, Color hl, const char *s, const int *pos, int npos)
{
	int size4 = MAX(4, (int)(size * 4 + .5f));
	uint32_t cp;
	y = floorf(y + .5f);
	for (int n, off = 0; (n = utf8_decode(s + off, &cp)); off += n) {
		CharInfo *ci = char_info(font, cp);
		float fx = floorf(x);
		Glyph *g = glyph(ci, size4, (int)((x - fx) * 4));
		if (g->w) {
			Color col = c;
			for (int i = 0; i < npos; i++) if (pos[i] == off) { col = hl; break; }
			bind(atlas);
			Rect r = {fx + g->ox, y + g->oy, fx + g->ox + g->w, y + g->oy + g->h};
			quad(r, (float)g->x / ATLAS, (float)g->y / ATLAS, (float)(g->x + g->w) / ATLAS, (float)(g->y + g->h) / ATLAS,
				col, (float[4]){0}, M_GLYPH);
		}
		x += ci->adv * size4 / 4;
	}
	return x;
}

float gfx_text(int font, float size, float x, float y, Color c, const char *s)
{
	return gfx_text_hl(font, size, x, y, c, c, s, NULL, 0);
}

float gfx_text_width(int font, float size, const char *s)
{
	float w = 0;
	uint32_t cp;
	int size4 = MAX(4, (int)(size * 4 + .5f));
	for (int n; (n = utf8_decode(s, &cp)); s += n) w += char_info(font, cp)->adv * size4 / 4;
	return w;
}

/* The application's icon, drawn from the same file the desktop uses. */
static fz_pixmap *logo_render(int px)
{
	size_t n = (size_t)(logo_svg_end - logo_svg);
	fz_buffer *buf = NULL;
	fz_document *doc = NULL;
	fz_page *page = NULL;
	fz_pixmap *pix = NULL;
	fz_var(buf); fz_var(doc); fz_var(page); fz_var(pix);
	fz_try(fctx) {
		buf = fz_new_buffer_from_copied_data(fctx, logo_svg, n);
		unsigned char *p = NULL;
		size_t len = fz_buffer_storage(fctx, buf, &p);
		/* MuPDF draws no SVG gradients: give the wings one colour instead */
		for (size_t i = 0; i + 7 <= len; i++) if (!memcmp(p + i, "url(#p)", 7)) memcpy(p + i, "#f3efe6", 7);
		doc = fz_open_document_with_buffer(fctx, "image/svg+xml", buf);
		page = fz_load_page(fctx, doc, 0);
		fz_rect r = fz_bound_page(fctx, page);
		pix = fz_new_pixmap_from_page(fctx, page, fz_scale((float)px / (r.x1 - r.x0), (float)px / (r.y1 - r.y0)), fz_device_rgb(fctx), 1);
	} fz_always(fctx) {
		fz_drop_page(fctx, page);
		fz_drop_document(fctx, doc);
		fz_drop_buffer(fctx, buf);
	} fz_catch(fctx) {
		fz_report_error(fctx);
		pix = NULL;
	}
	return pix;
}

static fz_pixmap *webster_render(int px, bool dark)
{
	const unsigned char *from = dark ? mw_dark : mw_light, *end = dark ? mw_dark_end : mw_light_end;
	fz_buffer *buf = NULL;
	fz_image *img = NULL;
	fz_pixmap *full = NULL, *pix = NULL;
	fz_var(buf); fz_var(img); fz_var(full); fz_var(pix);
	fz_try(fctx) {
		buf = fz_new_buffer_from_copied_data(fctx, from, (size_t)(end - from));
		img = fz_new_image_from_buffer(fctx, buf);
		full = fz_get_pixmap_from_image(fctx, img, NULL, NULL, NULL, NULL);
		pix = fz_scale_pixmap(fctx, full, 0, 0, (float)px, (float)px, NULL);
	} fz_always(fctx) {
		fz_drop_pixmap(fctx, full);
		fz_drop_image(fctx, img);
		fz_drop_buffer(fctx, buf);
	} fz_catch(fctx) {
		fz_report_error(fctx);
		pix = NULL;
	}
	return pix;
}

void gfx_webster_logo(float x, float y, int px, bool dark)
{
	static struct { int px; bool dark; GLuint tex; } made;
	if (made.px != px || made.dark != dark) {
		fz_pixmap *pix = webster_render(px, dark);
		if (!pix || pix->n != 4) { fz_drop_pixmap(fctx, pix); return; }
		flush();
		if (made.tex) gfx_tex_free(made.tex);
		made.tex = gfx_tex_new(pix->w, pix->h);
		made.px = px; made.dark = dark;
		gfx_tex_upload(made.tex, pix->w, pix->h, pix->samples);
		fz_drop_pixmap(fctx, pix);
	}
	bind(made.tex);
	static const float none[4];
	quad((Rect){x, y, x + (float)px, y + (float)px}, 0, 0, 1, 1, 0xffffffff, none, M_IMAGE);
}

static struct { int px; GLuint tex; } logos[4];
static int nlogo;

void gfx_logo(float cx, float cy, float size, float alpha)
{
	int px = (int)(size + .5f), i = 0;
	while (i < COUNT(logos) && logos[i].px != px) i++;
	if (i == COUNT(logos)) { /* rendered once for each size in use */
		fz_pixmap *pix = logo_render(px);
		if (!pix) return;
		flush();
		i = nlogo++ % COUNT(logos);
		if (logos[i].tex) gfx_tex_free(logos[i].tex);
		logos[i].tex = gfx_tex_new(pix->w, pix->h);
		logos[i].px = px;
		gfx_tex_upload(logos[i].tex, pix->w, pix->h, pix->samples);
		fz_drop_pixmap(fctx, pix);
	}
	float x = floorf(cx - (float)px / 2), y = floorf(cy - (float)px / 2);
	bind(logos[i].tex);
	static const float none[4];
	quad((Rect){x, y, x + (float)px, y + (float)px}, 0, 0, 1, 1, with_alpha(0xffffffff, alpha), none, M_IMAGE);
}

SDL_Surface *gfx_logo_surface(int px)
{
	fz_pixmap *pix = logo_render(px);
	if (!pix) return NULL;
	SDL_Surface *s = SDL_CreateSurface(pix->w, pix->h, SDL_PIXELFORMAT_RGBA32);
	for (int y = 0; s && y < pix->h; y++) {
		const uint8_t *from = pix->samples + (size_t)y * (size_t)pix->stride;
		uint8_t *to = (uint8_t *)s->pixels + (size_t)y * (size_t)s->pitch;
		for (int x = 0; x < pix->w; x++) { /* SDL wants straight alpha */
			int a = from[x * 4 + 3];
			for (int k = 0; k < 3; k++) to[x * 4 + k] = (uint8_t)(a ? MIN(from[x * 4 + k] * 255 / a, 255) : 0);
			to[x * 4 + 3] = (uint8_t)a;
		}
	}
	fz_drop_pixmap(fctx, pix);
	return s;
}

float gfx_text_fit(int font, float size, float x, float y, float maxw, bool keep_end, Color c, const char *s)
{
	if (gfx_text_width(font, size, s) <= maxw) return gfx_text(font, size, x, y, c, s);
	float dots = gfx_text_width(font, size, "\xe2\x80\xa6");
	if (dots > maxw) return x;
	uint32_t cp;
	if (keep_end) {
		float w = gfx_text_width(font, size, s) + dots;
		while (w > maxw && *s) { char one[5] = {0}; int n = utf8_decode(s, &cp); memcpy(one, s, (size_t)n); w -= gfx_text_width(font, size, one); s += n; }
		x = gfx_text(font, size, x, y, c, "\xe2\x80\xa6");
		return gfx_text(font, size, x, y, c, s);
	}
	char *cut = xstrdup(s);
	float w = dots;
	int off = 0;
	for (int n; (n = utf8_decode(s + off, &cp)); off += n) {
		w += char_info(font, cp)->adv * (float)MAX(4, (int)(size * 4 + .5f)) / 4;
		if (w > maxw) break;
	}
	cut[off] = 0;
	x = gfx_text(font, size, x, y, c, cut);
	free(cut);
	return gfx_text(font, size, x, y, c, "\xe2\x80\xa6");
}
