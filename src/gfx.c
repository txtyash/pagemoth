/* One shader, one batch: rounded shapes, text and page textures all go
 * through the same vertex format, so a whole frame is a handful of draws. */
#include "pagemoth.h"
#include <SDL3/SDL_opengl.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define GL_FUNCS(X) X(Viewport) X(ClearColor) X(Clear) X(Enable) X(Disable) X(BlendFunc) X(Scissor) \
	X(GenTextures) X(DeleteTextures) X(BindTexture) X(TexImage2D) X(TexSubImage2D) X(TexParameteri) X(PixelStorei) X(DrawArrays) X(GetString)
#define GL_EXTS(X) X(PFNGLCREATESHADERPROC, CreateShader) X(PFNGLSHADERSOURCEPROC, ShaderSource) \
	X(PFNGLCOMPILESHADERPROC, CompileShader) X(PFNGLGETSHADERIVPROC, GetShaderiv) X(PFNGLGETSHADERINFOLOGPROC, GetShaderInfoLog) \
	X(PFNGLCREATEPROGRAMPROC, CreateProgram) X(PFNGLATTACHSHADERPROC, AttachShader) X(PFNGLLINKPROGRAMPROC, LinkProgram) \
	X(PFNGLGETPROGRAMIVPROC, GetProgramiv) X(PFNGLUSEPROGRAMPROC, UseProgram) X(PFNGLGETUNIFORMLOCATIONPROC, GetUniformLocation) \
	X(PFNGLUNIFORM1IPROC, Uniform1i) X(PFNGLUNIFORM1FPROC, Uniform1f) X(PFNGLUNIFORM2FPROC, Uniform2f) X(PFNGLUNIFORM3FPROC, Uniform3f) \
	X(PFNGLGENBUFFERSPROC, GenBuffers) X(PFNGLBINDBUFFERPROC, BindBuffer) X(PFNGLBUFFERDATAPROC, BufferData) \
	X(PFNGLGENVERTEXARRAYSPROC, GenVertexArrays) X(PFNGLBINDVERTEXARRAYPROC, BindVertexArray) \
	X(PFNGLENABLEVERTEXATTRIBARRAYPROC, EnableVertexAttribArray) X(PFNGLVERTEXATTRIBPOINTERPROC, VertexAttribPointer) \
	X(PFNGLBINDATTRIBLOCATIONPROC, BindAttribLocation)

static struct {
#define F(n) __typeof__(&gl##n) n;
	GL_FUNCS(F)
#undef F
#define F(t, n) t n;
	GL_EXTS(F)
#undef F
} gl;

typedef struct { float x, y, u, v; uint8_t c[4]; float p[4], mode; } Vert;
enum { M_FILL, M_GLYPH, M_PAGE, M_PAPER, M_BORDER, M_SHADOW };
#define BATCH 6144

static SDL_GLContext glctx;
static GLuint prog, vbo, vao, atlas, bound;
static GLint u_view, u_dark, u_keep, u_paper, u_bg, u_fg;
static Vert batch[BATCH];
static int nbatch, view_h, blend_mode;

static const char *const vs_src =
	"in vec2 a_pos; in vec2 a_uv; in vec4 a_col; in vec4 a_p; in float a_mode;\n"
	"uniform vec2 u_view; out vec2 v_uv; out vec4 v_col; out vec4 v_p; out float v_mode;\n"
	"void main() { v_uv = a_uv; v_col = a_col; v_p = a_p; v_mode = a_mode;\n"
	"  gl_Position = vec4(a_pos.x / u_view.x * 2.0 - 1.0, 1.0 - a_pos.y / u_view.y * 2.0, 0.0, 1.0); }\n";

/* Dark pages: luma is inverted while the colour difference is kept, so a blue
 * link stays blue and a red curve stays red, and black-on-white maps exactly
 * to the configured foreground and background. Texture alpha is a mask: zero
 * marks photos, which are left alone and only dimmed a little. */
static const char *const fs_src =
	"in vec2 v_uv; in vec4 v_col; in vec4 v_p; in float v_mode; out vec4 o;\n"
	"uniform sampler2D u_tex; uniform float u_dark, u_keep; uniform vec3 u_paper, u_bg, u_fg;\n"
	"float box(vec2 p, vec2 b, float r) { vec2 q = abs(p) - b + r; return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r; }\n"
	"vec3 recolor(vec3 c, float mask) {\n"
	"  vec3 inv = clamp(c + 1.0 - 2.0 * dot(c, vec3(0.299, 0.587, 0.114)), 0.0, 1.0);\n"
	"  vec3 dark = mix(c * 0.88, u_bg + inv * (u_fg - u_bg), mask);\n"
	"  return mix(mix(c, c * u_paper, mask), dark, u_dark); }\n"
	"void main() { int m = int(v_mode + 0.5); vec4 c = v_col;\n"
	"  if (m == 0) { if (v_p.z >= 0.0) c.a *= clamp(0.5 - box(v_uv, v_p.xy, v_p.z), 0.0, 1.0); }\n"
	"  else if (m == 1) c.a *= texture(u_tex, v_uv).r;\n"
	"  else if (m == 2) { vec4 t = texture(u_tex, min(v_uv, v_p.xy)); c = vec4(recolor(t.rgb, max(t.a, 1.0 - u_keep)), c.a); }\n"
	"  else if (m == 3) c = vec4(recolor(vec3(1.0), 1.0), c.a);\n"
	"  else if (m == 4) { float d = box(v_uv, v_p.xy, v_p.z); c.a *= clamp(0.5 - d, 0.0, 1.0) * clamp(0.5 + d + v_p.w, 0.0, 1.0); }\n"
	"  else { float d = box(v_uv, v_p.xy, v_p.z) / v_p.w; float s = clamp(0.5 - 0.5 * d, 0.0, 1.0); c.a *= s * s * (3.0 - 2.0 * s); }\n"
	"  o = vec4(c.rgb * c.a, c.a); }\n";

/* ---- embedded fonts and the glyph atlas ---- */
#ifndef ASSET_DIR
#define ASSET_DIR "assets"
#endif
#ifdef __APPLE__
#define EMBED(sym, path) __asm__(".const_data\n.globl _" #sym "\n_" #sym ":\n.incbin \"" path "\"\n.globl _" #sym "_end\n_" #sym "_end:\n.byte 0\n.text\n")
#else
#define EMBED(sym, path) __asm__(".pushsection .rodata\n.globl " #sym "\n" #sym ":\n.incbin \"" path "\"\n.globl " #sym "_end\n" #sym "_end:\n.byte 0\n.popsection\n")
#endif
EMBED(font_regular, ASSET_DIR "/Inter-Regular.ttf");
EMBED(font_bold, ASSET_DIR "/Inter-SemiBold.ttf");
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

static void quad(Rect r, float u0, float v0, float u1, float v1, Color c, const float p[4], int mode)
{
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

static GLuint shader(GLenum type, const char *head, const char *src, const char **error)
{
	static char log[512];
	const char *parts[2] = {head, src};
	GLuint s = gl.CreateShader(type);
	gl.ShaderSource(s, 2, parts, NULL);
	gl.CompileShader(s);
	GLint ok = 0;
	gl.GetShaderiv(s, GL_COMPILE_STATUS, &ok);
	if (!ok) { gl.GetShaderInfoLog(s, sizeof log, NULL, log); *error = log; }
	return s;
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
	GLuint vs = shader(GL_VERTEX_SHADER, head, vs_src, error), fs = shader(GL_FRAGMENT_SHADER, head, fs_src, error);
	if (*error) return false;
	prog = gl.CreateProgram();
	gl.AttachShader(prog, vs);
	gl.AttachShader(prog, fs);
	static const char *const attrs[] = {"a_pos", "a_uv", "a_col", "a_p", "a_mode"};
	for (int i = 0; i < 5; i++) gl.BindAttribLocation(prog, (GLuint)i, attrs[i]);
	gl.LinkProgram(prog);
	GLint ok = 0;
	gl.GetProgramiv(prog, GL_LINK_STATUS, &ok);
	if (!ok) { *error = "shader link failed"; return false; }
	gl.UseProgram(prog);
	gl.Uniform1i(gl.GetUniformLocation(prog, "u_tex"), 0);
	u_view = gl.GetUniformLocation(prog, "u_view");
	u_dark = gl.GetUniformLocation(prog, "u_dark");
	u_keep = gl.GetUniformLocation(prog, "u_keep");
	u_paper = gl.GetUniformLocation(prog, "u_paper");
	u_bg = gl.GetUniformLocation(prog, "u_bg");
	u_fg = gl.GetUniformLocation(prog, "u_fg");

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

void gfx_quit(void)
{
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
	view_h = h;
	gl.Viewport(0, 0, w, h);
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
		w += char_info(font, cp)->adv * size;
		if (w > maxw) break;
	}
	cut[off] = 0;
	x = gfx_text(font, size, x, y, c, cut);
	free(cut);
	return gfx_text(font, size, x, y, c, "\xe2\x80\xa6");
}
