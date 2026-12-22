// 2D drawing for every SDL renderer: all of it becomes batched textured triangles.
#include "render.h"

#include <SDL3/SDL.h>
#include <stdio.h>
#include <string.h>
#if defined(__EMSCRIPTEN__)
#include <emscripten.h>
#endif

#include "gfx_sdl.h"
#include "mods.h"
#include "sheet_rects.h"
#if PORT_ULTRA
#include "sheet_rects_ultra.h"
#define ULTRA_RECTS(t) t
#else
#define ULTRA_RECTS(t) nullptr
#endif
#ifdef TEST_RECORD
#include "audio_port.h"
#endif

#if defined(_WIN32)
const char* const kRendererNames[] = {"DirectX", "OpenGL", "Vulkan", "Software"};
static const char* const kDrivers[] = {"direct3d11", "opengl", "vulkan", "software"};
#elif PORT_WEB
const char* const kRendererNames[] = {"WebGL"};
static const char* const kDrivers[] = {"opengles2"};
#elif PORT_ANDROID
const char* const kRendererNames[] = {"OpenGL ES", "Vulkan", "Software"};
static const char* const kDrivers[] = {"opengles2", "vulkan", "software"};
#else
const char* const kRendererNames[] = {"OpenGL", "Vulkan", "Software"};
static const char* const kDrivers[] = {"opengl", "vulkan", "software"};
#endif
const int kRendererCount = sizeof kDrivers / sizeof kDrivers[0];

namespace gfx {
u32 drawCalls = 0;
u32 drawCallsLive = 0;

static SDL_Window* sWindow;
static SDL_Renderer* sRenderer;
static bool sSoftware;
static float sScale = 1, sOx, sOy;
static float sWinW = 1280, sWinH = 720;
static float sSafeL = 0, sSafeT = 0, sSafeR = 0, sSafeB = 0;
static float sClipX0, sClipY0, sClipX1 = 1280, sClipY1 = 720;  // where drawing lands right now
static float sBaseX, sBaseY, sShakeX, sShakeY;
static bool sShaking;
static bool sMenuShake;  // the menus shake too, for the Quit Game blast
static char sShotPath[300];
#if PORT_GALLERY
static void (*sPostShotOverlay)() = nullptr;
void setPostShotOverlay(void (*fn)()) { sPostShotOverlay = fn; }
#endif
static float sShotArea[4];  // part of the frame to keep, as fractions of it; no width keeps all of it
static int sShotResult;     // 1 saved, -1 failed, 0 nothing yet
#ifdef TEST_RECORD
static FILE* sRecord;  // trailer capture: ffmpeg, taking every frame
#endif

struct Sheet {
	SDL_Texture* tex;
	const SheetRect* rects;
	float w, h;
};
static Sheet sSheets[SHEET_COUNT];
static int sLoadedBoard = -1;

static constexpr int kBatchMax = 60000;
static SDL_Vertex* sBatch;
static int sBatchCount;
static SDL_Texture* sBatchTex;
static bool sAdditive = false;

SDL_Renderer* renderer() { return sRenderer; }
SDL_Window* window() { return sWindow; }
bool softwareRenderer() { return sSoftware; }
void requestShot(const char* path) { snprintf(sShotPath, sizeof sShotPath, "%s", path); }

static float sPresentMs;
static unsigned sTrisLive, sTris;
float presentMs() { return sPresentMs; }
unsigned trisDrawn() { return sTris; }

static void flush() {
	if (sBatchCount == 0) return;
	sTrisLive += (unsigned)sBatchCount / 3;
	SDL_RenderGeometry(sRenderer, sBatchTex, sBatch, sBatchCount, nullptr, 0);
	sBatchCount = 0;
	drawCallsLive++;
}

static float sInterpAlpha = 1.0f;
static float sMenuUiScale = 1.0f;
static bool sHdrActive = false;
static float sHdrTestScale = 0.0f;
void setInterpAlpha(float a) { sInterpAlpha = SDL_clamp(a, 0.0f, 1.0f); }
float interpAlpha() { return sInterpAlpha; }
float menuUiScale() { return sMenuUiScale; }
void setMenuUiScale(float s) { sMenuUiScale = s; }
bool hdrActive() { return sHdrActive; }
float hdrPaperScale() {
	return SDL_clamp(gSave.hdrPaperWhite / 80.0f, 1.0f, 4.0f);
}
float hdrPeakScale() {
	return SDL_clamp(gSave.hdrPeakNits / 80.0f, hdrPaperScale() * 1.15f, 18.75f);
}
float displayAutoUiScale() {
	if (isPortrait()) return 1.12f;
	int pw = 1280, ph = 720;
	if (sWindow) SDL_GetWindowSizeInPixels(sWindow, &pw, &ph);
	if (ph >= 2000) return 0.75f;  // 4K
	if (ph >= 1300) return 0.85f;  // 1440p
	if (ph < 600) return 1.10f;    // small screen
	return 1.0f;                   // 720p / 1080p
}

static void syncHdrColorScale() {
#if !PORT_ANDROID && !PORT_WEB
	if (sHdrActive && sRenderer) {
		const float s = sHdrTestScale > 0.0f ? sHdrTestScale : (sAdditive ? hdrPeakScale() : hdrPaperScale());
		SDL_SetRenderColorScale(sRenderer, s);
	}
#endif
}

void setHdrTestScale(float scale) {
	flush();
	sHdrTestScale = scale;
	syncHdrColorScale();
}

bool isAdditive() { return sAdditive; }

void setAdditive(bool on) {
	if (on == sAdditive) return;
	flush();
	sAdditive = on;
	const SDL_BlendMode mode = on ? SDL_BLENDMODE_ADD : SDL_BLENDMODE_BLEND;
	if (sRenderer) SDL_SetRenderDrawBlendMode(sRenderer, mode);
	for (int i = 0; i < SHEET_COUNT; i++) {
		if (sSheets[i].tex) SDL_SetTextureBlendMode(sSheets[i].tex, mode);
	}
	syncHdrColorScale();
}

SDL_Vertex* reserveTris(SDL_Texture* tex, int count) {
	if (count > kBatchMax) return nullptr;
	if (tex != sBatchTex || sBatchCount + count > kBatchMax) {
		flush();
		sBatchTex = tex;
	}
	SDL_Vertex* at = sBatch + sBatchCount;
	sBatchCount += count;
	return at;
}

void pushTris(SDL_Texture* tex, const SDL_Vertex* v, int count) {
	if (sClipX0 > 0.0f || sClipY0 > 0.0f || sClipX1 < sWinW || sClipY1 < sWinH) {
		for (int i = 0; i + 2 < count; i += 3) {
			const float cx = (v[i].position.x + v[i + 1].position.x + v[i + 2].position.x) * (1.0f / 3.0f);
			const float cy = (v[i].position.y + v[i + 1].position.y + v[i + 2].position.y) * (1.0f / 3.0f);
			if (cx < sClipX0 || cx > sClipX1 || cy < sClipY0 || cy > sClipY1) continue;
			if (SDL_Vertex* at = reserveTris(tex, 3)) SDL_memcpy(at, v + i, 3 * sizeof(SDL_Vertex));
		}
		return;
	}
	if (SDL_Vertex* at = reserveTris(tex, count)) SDL_memcpy(at, v, (size_t)count * sizeof(SDL_Vertex));
}

SDL_Surface* loadPng(const char* path) {
	u8* buf = nullptr;
	size_t sz = 0;
	if (mods::readAsset(path, &buf, &sz)) {
		SDL_IOStream* io = SDL_IOFromConstMem(buf, sz);
		SDL_Surface* modSurf = io ? SDL_LoadPNG_IO(io, true) : nullptr;
		free(buf);
		if (modSurf) return modSurf;
		fprintf(stderr, "[mods] ignoring invalid PNG override %s\n", path);
	}
	char full[512];
#if PORT_ANDROID
	snprintf(full, sizeof full, "romfs/%s", path);  // assets inside the APK
#else
	snprintf(full, sizeof full, "%sromfs/%s", SDL_GetBasePath() ? SDL_GetBasePath() : "", path);
#endif
	SDL_Surface* s = SDL_LoadPNG(full);
	if (!s) fprintf(stderr, "[gfx] failed to load %s: %s\n", full, SDL_GetError());
	return s;
}

bool lowMemory() {
#if PORT_ANDROID
	static const bool low = SDL_GetSystemRAM() < 3000;
	return low;
#else
	return false;
#endif
}

// Texture Quality: Low halves the 2D art and the 3D skins, Medium only the 3D skins. A phone short on
// memory always gets Low.
SDL_Surface* halveForQuality(SDL_Surface* s, int keepFrom) {
	int quality = lowMemory() ? 0 : gSave.texQuality;
	if (!s || quality >= keepFrom) return s;
	SDL_Surface* half = SDL_ScaleSurface(s, s->w / 2, s->h / 2, SDL_SCALEMODE_LINEAR);
	if (!half) return s;
	SDL_DestroySurface(s);
	return half;
}

static bool loadSheet(SheetId id, const char* path, const SheetRect* rects) {
	SDL_Surface* s = loadPng(path);
	if (!s) return false;
	// Coordinates stay in full-size pixels, since a half-size sheet covers the same 0 to 1. Text stays sharp.
	const float fullW = (float)s->w, fullH = (float)s->h;
	if (id != SHEET_FONT && id != SHEET_LOGO) s = halveForQuality(s, 1);
	const int maxTex = (int)SDL_GetNumberProperty(SDL_GetRendererProperties(sRenderer), SDL_PROP_RENDERER_MAX_TEXTURE_SIZE_NUMBER, 4096);
	while (s && maxTex > 0 && (s->w > maxTex || s->h > maxTex) && s->w >= 2 && s->h >= 2) {
		SDL_Surface* half = SDL_ScaleSurface(s, s->w / 2, s->h / 2, SDL_SCALEMODE_LINEAR);
		if (!half) break;
		SDL_DestroySurface(s);
		s = half;
	}
	SDL_Texture* t = SDL_CreateTextureFromSurface(sRenderer, s);
	while (!t && s && s->w >= 512 && s->h >= 512) {
		SDL_Surface* half = SDL_ScaleSurface(s, s->w / 2, s->h / 2, SDL_SCALEMODE_LINEAR);
		if (!half) break;
		SDL_DestroySurface(s);
		s = half;
		t = SDL_CreateTextureFromSurface(sRenderer, s);
	}
	Sheet& sh = sSheets[id];
	if (t) {
		flush();
		if (sBatchTex == sh.tex) sBatchTex = nullptr;
		if (sh.tex) SDL_DestroyTexture(sh.tex);
		sh.tex = t;
		sh.rects = rects;
		sh.w = fullW;
		sh.h = fullH;
		SDL_SetTextureBlendMode(t, sAdditive ? SDL_BLENDMODE_ADD : SDL_BLENDMODE_BLEND);
		SDL_SetTextureScaleMode(t, SDL_SCALEMODE_LINEAR);
	}
	SDL_DestroySurface(s);
	return t != nullptr;
}

// Textures: Ultra loads the 4K art from romfs/gfx4k. A sheet whose 4K file is missing, or too big for the
// graphics card, falls back to the normal one, so Ultra can never leave the game without art.
static bool sUltraLoaded;
bool ultraArt() { return PORT_ULTRA && gSave.texQuality == 3 && !lowMemory() && !sSoftware; }
bool ultraLoaded() { return sUltraLoaded; }

static bool loadArt(SheetId id, const char* name, const SheetRect* rects, const SheetRect* ultraRects) {
	char path[48];
	if (ultraRects && ultraArt()) {
		snprintf(path, sizeof path, "gfx4k/%s.png", name);
		if (loadSheet(id, path, ultraRects)) {
			if (id == SHEET_SPRITES) sUltraLoaded = true;
			return true;
		}
	}
	if (id == SHEET_SPRITES) sUltraLoaded = false;
	snprintf(path, sizeof path, "gfx/%s.png", name);
	return loadSheet(id, path, rects);
}

static bool loadAllSheets() {
	return loadArt(SHEET_FONT, "font", kRectsFont, ULTRA_RECTS(kRectsFontUltra)) & loadArt(SHEET_SPRITES, "sprites", kRectsSprites, ULTRA_RECTS(kRectsSpritesUltra)) &
	       loadArt(SHEET_LOGO, "logo", kRectsLogo, ULTRA_RECTS(kRectsLogoUltra)) & loadArt(SHEET_FRUIT, "fruit", kRectsFruit, ULTRA_RECTS(kRectsFruitUltra));
}

bool init() {
	int choice = gSave.renderer < kRendererCount ? gSave.renderer : 0;
	const char* forced = SDL_getenv("FRUIT_SLICER_RENDERER");
	const char* driver = forced ? forced : kDrivers[choice];
	// Software draws every pixel on the CPU, so on a scaled screen it gets a window of plain pixels instead.
	Uint32 flags = SDL_WINDOW_RESIZABLE;
	if (strcmp(driver, "software") != 0) flags |= SDL_WINDOW_HIGH_PIXEL_DENSITY;
#if PORT_ANDROID
	flags |= SDL_WINDOW_FULLSCREEN;
	SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight Portrait PortraitUpsideDown");  // the field follows any shape
#endif
#ifdef BOSS_TEST_APP
	sWindow = SDL_CreateWindow("Fruit Slicer - Orchard Blast Boss Test", 1280, 720, flags);
#else
	sWindow = SDL_CreateWindow("Fruit Slicer", 1280, 720, flags);
#endif
	if (!sWindow) {
		fprintf(stderr, "[gfx] no window: %s\n", SDL_GetError());
		return false;
	}
#if !PORT_WEB  // a phone's browser can be narrower than this
	SDL_SetWindowMinimumSize(sWindow, 360, 360);  // any shape: an upright window gets a tall field (updateField)
#endif
#if !PORT_ANDROID && !PORT_WEB
	if (gSave.hdrOn && (strcmp(driver, "direct3d11") == 0 || strcmp(driver, "direct3d12") == 0 || strcmp(driver, "vulkan") == 0)) {
		const SDL_DisplayID d = SDL_GetDisplayForWindow(sWindow);
		const SDL_PropertiesID dprops = d ? SDL_GetDisplayProperties(d) : 0;
		const bool osHdr = (dprops && SDL_GetBooleanProperty(dprops, SDL_PROP_DISPLAY_HDR_ENABLED_BOOLEAN, false)) || port::win32HdrEnabled();
		if (osHdr) {
			SDL_PropertiesID rprops = SDL_CreateProperties();
			SDL_SetPointerProperty(rprops, SDL_PROP_RENDERER_CREATE_WINDOW_POINTER, sWindow);
			SDL_SetStringProperty(rprops, SDL_PROP_RENDERER_CREATE_NAME_STRING, driver);
			SDL_SetNumberProperty(rprops, SDL_PROP_RENDERER_CREATE_OUTPUT_COLORSPACE_NUMBER, SDL_COLORSPACE_SRGB_LINEAR);
			sRenderer = SDL_CreateRendererWithProperties(rprops);
			SDL_DestroyProperties(rprops);
			if (sRenderer) {
				sHdrActive = true;
				fprintf(stderr, "[gfx] HDR linear scRGB output enabled\n");
			}
		}
	}
#endif
	if (!sRenderer) sRenderer = SDL_CreateRenderer(sWindow, driver);
	if (!sRenderer) {
		// Not every machine has every API, so a bad choice must never stop the game from starting.
		// The others are tried in the menu's order, and the one that works becomes the setting.
		fprintf(stderr, "[gfx] %s unavailable: %s\n", driver, SDL_GetError());
		for (int i = 0; i < kRendererCount && !sRenderer; i++) {
			if (!forced && i == choice) continue;
			sRenderer = SDL_CreateRenderer(sWindow, kDrivers[i]);
			if (sRenderer && !forced) {
				char note[96];
				snprintf(note, sizeof note, "%s would not start, so the game uses %s.", kRendererNames[choice], kRendererNames[i]);
				port::setNotice(note);
				gSave.renderer = (u8)i;
				saveWrite();
			}
		}
		if (!sRenderer) sRenderer = SDL_CreateRenderer(sWindow, nullptr);
	}
	if (!sRenderer) {
		fprintf(stderr, "[gfx] no renderer: %s\n", SDL_GetError());
		return false;
	}
	const char* name = SDL_GetRendererName(sRenderer);
	sSoftware = name && strcmp(name, "software") == 0;
	fprintf(stderr, "[gfx] renderer %s\n", name ? name : "?");
#if defined(AUTOTEST) || defined(TEST_SHOTS)
	// Windows programs have nowhere to print, so test runs leave the name in a file too.
	if (const char* dir = SDL_getenv("FRUIT_SLICER_SHOTS")) {
		char namePath[512];
		snprintf(namePath, sizeof namePath, "%s/renderer.txt", dir);
		if (FILE* f = fopen(namePath, "w")) {
			fputs(name ? name : "?", f);
			fclose(f);
		}
	}
#endif
	SDL_SetRenderDrawBlendMode(sRenderer, SDL_BLENDMODE_BLEND);
	syncHdrColorScale();
	sBatch = (SDL_Vertex*)SDL_malloc(kBatchMax * sizeof(SDL_Vertex));
	if (!sBatch) return false;
	bool ok = loadAllSheets();
	sync();
	return ok && sSheets[SHEET_BOARD].tex;
}

int loadStepCount() { return 1; }
void loadStep(int) { sync(); }

// The font and logo only change size for Ultra, so they reload only when Ultra comes or goes.
static SDL_Texture* sModIcons[mods::kMaxMods];
static u32 sModIconGen = 0;

static void clearModIcons() {
	for (int i = 0; i < mods::kMaxMods; i++) {
		if (sModIcons[i]) {
			SDL_DestroyTexture(sModIcons[i]);
			sModIcons[i] = nullptr;
		}
	}
	sModIconGen = mods::iconGen();
}

void toScreen(float x, float y, float* sx, float* sy);
static void quad(SDL_Texture* tex, const SheetRect& r, float tw, float th, const float xs[4], const float ys[4], u32 color);
void drawModIcon(int modIdx, float x, float y, float sz) {
	if (sModIconGen != mods::iconGen()) clearModIcons();
	const mods::ModInfo* m = mods::get(modIdx);
	if (m && m->hasIcon && m->iconPng && m->iconSize > 0 && modIdx >= 0 && modIdx < mods::kMaxMods) {
		if (!sModIcons[modIdx]) {
			SDL_IOStream* io = SDL_IOFromConstMem(m->iconPng, m->iconSize);
			SDL_Surface* s = io ? SDL_LoadPNG_IO(io, true) : nullptr;
			if (s) {
				sModIcons[modIdx] = SDL_CreateTextureFromSurface(sRenderer, s);
				SDL_DestroySurface(s);
				if (sModIcons[modIdx]) SDL_SetTextureScaleMode(sModIcons[modIdx], SDL_SCALEMODE_LINEAR);
			}
		}
		if (sModIcons[modIdx]) {
			float x0, y0;
			toScreen(x, y, &x0, &y0);
			const float x1 = x0 + sz * sScale, y1 = y0 + sz * sScale;
			const float xs[4] = {x0, x1, x1, x0}, ys[4] = {y0, y0, y1, y1};
			const SheetRect r = {0, 0, (float)sModIcons[modIdx]->w, (float)sModIcons[modIdx]->h, (float)sModIcons[modIdx]->w, (float)sModIcons[modIdx]->h};
			quad(sModIcons[modIdx], r, (float)sModIcons[modIdx]->w, (float)sModIcons[modIdx]->h, xs, ys, WHITE);
			return;
		}
	}
	rect(x, y, sz, sz, rgba(8, 10, 14, 255));
	rect(x, y, sz, 1.5f, rgba(90, 96, 110, 220));
	rect(x, y + sz - 1.5f, sz, 1.5f, rgba(90, 96, 110, 220));
	text("?", x + sz * 0.5f, y + sz * 0.24f, sz * 0.017f, WHITE, ALIGN_CENTER);
}

void reloadAll() {
	clearModIcons();
	loadAllSheets();
	sLoadedBoard = -1;
	sync();
	m3dport::reloadTextures();
}

void reloadTextures() {
	if (ultraArt() != sUltraLoaded || !sSheets[SHEET_FONT].tex || !sSheets[SHEET_LOGO].tex) {
		loadAllSheets();
	} else {
		loadArt(SHEET_SPRITES, "sprites", kRectsSprites, ULTRA_RECTS(kRectsSpritesUltra));
		loadArt(SHEET_FRUIT, "fruit", kRectsFruit, ULTRA_RECTS(kRectsFruitUltra));
	}
	sLoadedBoard = -1;
	sync();
	m3dport::reloadTextures();
}

// Render Scale: anything but 100% draws into a texture of that size, which is then stretched to the window.
static SDL_Texture* sTarget;
static int sTargetW, sTargetH;
static float sRenderScale = 1;
static void updateField();

bool isPortrait() { return sWinH > sWinW; }

static void updateSafeArea() {
	sSafeL = sSafeT = sSafeR = sSafeB = 0;
	if (!sWindow) return;
#if PORT_ANDROID
	SDL_Rect safe{};
	int winPtW = 0, winPtH = 0;
	if (!SDL_GetWindowSafeArea(sWindow, &safe) || !SDL_GetWindowSize(sWindow, &winPtW, &winPtH) || winPtW <= 0 || winPtH <= 0) return;
	if (safe.w <= 0 || safe.h <= 0 || safe.x < 0 || safe.y < 0 || safe.x + safe.w > winPtW + 2 || safe.y + safe.h > winPtH + 2) return;
	const float sx = sWinW / (float)winPtW;
	const float sy = sWinH / (float)winPtH;
	sSafeL = SDL_clamp((float)safe.x * sx, 0.0f, sWinW * 0.14f);
	sSafeT = SDL_clamp((float)safe.y * sy, 0.0f, sWinH * 0.12f);
	sSafeR = SDL_clamp((float)(winPtW - (safe.x + safe.w)) * sx, 0.0f, sWinW * 0.14f);
	sSafeB = SDL_clamp((float)(winPtH - (safe.y + safe.h)) * sy, 0.0f, sWinH * 0.12f);
#elif PORT_WEB
	const int winPtW = EM_ASM_INT({ return Math.max(1, window.innerWidth || 1); });
	const int winPtH = EM_ASM_INT({ return Math.max(1, window.innerHeight || 1); });
	const float sx = sWinW / (float)winPtW;
	const float sy = sWinH / (float)winPtH;
	const int sl = EM_ASM_INT({
		if (!window._fsSafeProbe) {
			const d = document.createElement('div');
			d.style.cssText = 'position:fixed;left:env(safe-area-inset-left,0px);top:env(safe-area-inset-top,0px);right:env(safe-area-inset-right,0px);bottom:env(safe-area-inset-bottom,0px);pointer-events:none;visibility:hidden;';
			document.body.appendChild(d);
			window._fsSafeProbe = d;
		}
		return Math.round(parseFloat(getComputedStyle(window._fsSafeProbe).left) || 0);
	});
	const int st = EM_ASM_INT({ return Math.round(parseFloat(getComputedStyle(window._fsSafeProbe).top) || 0); });
	const int sr = EM_ASM_INT({ return Math.round(parseFloat(getComputedStyle(window._fsSafeProbe).right) || 0); });
	const int sb = EM_ASM_INT({ return Math.round(parseFloat(getComputedStyle(window._fsSafeProbe).bottom) || 0); });
	sSafeL = SDL_clamp((float)sl * sx, 0.0f, sWinW * 0.14f);
	sSafeT = SDL_clamp((float)st * sy, 0.0f, sWinH * 0.12f);
	sSafeR = SDL_clamp((float)sr * sx, 0.0f, sWinW * 0.14f);
	sSafeB = SDL_clamp((float)sb * sy, 0.0f, sWinH * 0.12f);
#endif
}

static void queryOutputSize(int* outW, int* outH) {
	int w = 1280, h = 720, pw = 0, ph = 0;
	const bool gotOut = sRenderer && SDL_GetCurrentRenderOutputSize(sRenderer, &w, &h) && w > 0 && h > 0;
	if (sWindow && SDL_GetWindowSizeInPixels(sWindow, &pw, &ph) && pw > 0 && ph > 0) {
		if (!gotOut || (w > h) != (pw > ph)) {
			w = pw;
			h = ph;
		}
	}
	if (w <= 0) w = 1280;
	if (h <= 0) h = 720;
	*outW = w;
	*outH = h;
}

void syncWindowSize() {
	if (!sWindow) return;
	int w = 1280, h = 720;
	queryOutputSize(&w, &h);
	sWinW = (float)w * sRenderScale;
	sWinH = (float)h * sRenderScale;
	updateSafeArea();
	updateField();
}

void reloadAllTextures() {
	if (sTarget) {
		SDL_DestroyTexture(sTarget);
		sTarget = nullptr;
	}
	loadAllSheets();
	sLoadedBoard = -1;
	sync();
	m3dport::reloadTextures();
}

void ensureTextures() {
	if (!sSheets[SHEET_SPRITES].tex || !sSheets[SHEET_LOGO].tex || !sSheets[SHEET_FONT].tex ||
	    !sSheets[SHEET_FRUIT].tex || !sSheets[SHEET_BOARD].tex) {
		reloadAllTextures();
	}
}

// Only the board on show is kept, which matters most for Ultra: a 4K board is about 33 MB.
void sync() {
	const int board = shownBoard();
	if (sLoadedBoard == board) return;
	char name[16];
	snprintf(name, sizeof name, "board%d", board);
	loadArt(SHEET_BOARD, name, kRectsBoard, ULTRA_RECTS(kRectsBoardUltra));
	sLoadedBoard = board;
}

void shutdown() {
#ifdef TEST_RECORD
	if (sRecord) pclose(sRecord);
	sRecord = nullptr;
#endif
	for (auto& s : sSheets)
		if (s.tex) SDL_DestroyTexture(s.tex);
	SDL_free(sBatch);
	sBatch = nullptr;
	if (sRenderer) SDL_DestroyRenderer(sRenderer);
	if (sWindow) SDL_DestroyWindow(sWindow);
}

void forceStereo(bool) {}
void setDepth(float) {}
float stereoPerZ() { return 0; }
void keepStickers(bool) {}  // the fruit sheet is always loaded here
bool stickersLoaded() { return sSheets[SHEET_FRUIT].tex != nullptr; }
bool onTop() { return false; }
void setShake(float dx, float dy) {
	sShakeX = dx;
	sShakeY = dy;
}
void shakeMenus(bool on) { sMenuShake = on; }
void setBase(float dx, float dy) {
	sBaseX = dx;
	sBaseY = dy;
}
void getOffset(float* x, float* y) {
	*x = sBaseX + (sShaking ? sShakeX : 0);
	*y = sBaseY + (sShaking ? sShakeY : 0);
}

float renderScaleNow() { return sRenderScale; }

#ifdef TEST_RECORD
// Trailer capture: every finished frame, raw, into ffmpeg, with the matching slice of sound. Test builds only.
static void recordFrame() {
	const char* dir = SDL_getenv("FRUIT_SLICER_RECORD");
	if (!dir) return;
	SDL_Surface* s = SDL_RenderReadPixels(sRenderer, nullptr);
	if (!s) return;
	SDL_Surface* rgb = SDL_ConvertSurface(s, SDL_PIXELFORMAT_RGB24);
	SDL_DestroySurface(s);
	if (!rgb) return;
	if (!sRecord) {
		char cmd[700];
		snprintf(cmd, sizeof cmd, "ffmpeg -loglevel error -y -f rawvideo -pix_fmt rgb24 -s %dx%d -r 60 -i - -c:v libx264 -preset veryfast -crf 8 -pix_fmt yuv444p '%s/video.mkv'", rgb->w, rgb->h, dir);
		sRecord = popen(cmd, "w");
	}
	if (sRecord)
		for (int y = 0; y < rgb->h; y++) fwrite((const Uint8*)rgb->pixels + y * rgb->pitch, 3, rgb->w, sRecord);
	SDL_DestroySurface(rgb);
	audioport::recordStep();
}
#endif

void beginFrame() {
	setAdditive(false);
	int w = 1280, h = 720;
	queryOutputSize(&w, &h);
	static int sPrevOutW = 0, sPrevOutH = 0;
	if ((sPrevOutW != w || sPrevOutH != h) && sPrevOutW > 0) {
		SDL_SetRenderViewport(sRenderer, nullptr);
		if (!sSheets[SHEET_SPRITES].tex || !sSheets[SHEET_LOGO].tex || !sSheets[SHEET_FONT].tex || !sSheets[SHEET_BOARD].tex) {
			reloadAllTextures();
		}
	}
	sPrevOutW = w;
	sPrevOutH = h;
	static const float kScales[] = {0.75f, 1.0f, 1.25f};
	float want = kScales[gSave.renderScale < 3 ? gSave.renderScale : 1];
	sRenderScale = 1;
	if (want != 1) {
		int tw = (int)(w * want), th = (int)(h * want);
		if (!sTarget || tw != sTargetW || th != sTargetH) {
			if (sTarget) SDL_DestroyTexture(sTarget);
			sTarget = SDL_CreateTexture(sRenderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, tw, th);
			if (sTarget) SDL_SetTextureScaleMode(sTarget, SDL_SCALEMODE_LINEAR);
			sTargetW = tw;
			sTargetH = th;
		}
		if (sTarget && SDL_SetRenderTarget(sRenderer, sTarget)) {
			sRenderScale = want;
			w = tw;
			h = th;
		}
	} else if (sTarget) {
		SDL_DestroyTexture(sTarget);
		sTarget = nullptr;
	}
	sWinW = (float)w;
	sWinH = (float)h;
	updateSafeArea();
	updateField();
	sClipX0 = sClipY0 = 0;
	sClipX1 = sWinW;
	sClipY1 = sWinH;
	SDL_SetRenderClipRect(sRenderer, nullptr);
	SDL_SetRenderDrawColor(sRenderer, 0, 0, 0, 255);
	SDL_RenderClear(sRenderer);
	drawCallsLive = 0;
}

void endFrame() {
	setAdditive(false);
	flush();
	if (sRenderScale != 1) {
		SDL_SetRenderTarget(sRenderer, nullptr);
		SDL_SetRenderClipRect(sRenderer, nullptr);
		SDL_RenderTexture(sRenderer, sTarget, nullptr, nullptr);
	}
	port::drawOverlay();
#ifdef TEST_RECORD
	recordFrame();
#endif
	if (sShotPath[0]) {
		bool ok = false;
		if (SDL_Surface* s = SDL_RenderReadPixels(sRenderer, nullptr)) {
			if (sShotArea[2] > 0) {
				// The window may be bigger than what Render Scale drew, so the area is kept as fractions.
				SDL_Rect r = {(int)(sShotArea[0] * s->w), (int)(sShotArea[1] * s->h), (int)(sShotArea[2] * s->w), (int)(sShotArea[3] * s->h)};
				SDL_Surface* part = r.w > 0 && r.h > 0 ? SDL_CreateSurface(r.w, r.h, s->format) : nullptr;
				SDL_SetSurfaceBlendMode(s, SDL_BLENDMODE_NONE);  // a straight copy
				if (part && SDL_BlitSurface(s, &r, part, nullptr)) ok = SDL_SavePNG(part, sShotPath);
				if (part) SDL_DestroySurface(part);
				SDL_DestroySurface(s);
			} else {
#if PORT_GALLERY && !defined(AUTOTEST)
				// Offload PNG compression & disk write to a background thread so F2 feels instantaneous.
				struct AsyncShot {
					SDL_Surface* surf;
					char path[384];
				};
				AsyncShot* job = (AsyncShot*)SDL_malloc(sizeof(AsyncShot));
				if (job) {
					job->surf = s;
					snprintf(job->path, sizeof job->path, "%s", sShotPath);
					SDL_Thread* th = SDL_CreateThread([](void* p) -> int {
						AsyncShot* j = (AsyncShot*)p;
						SDL_SavePNG(j->surf, j->path);
						SDL_DestroySurface(j->surf);
						SDL_free(j);
						return 0;
					}, "fs_shot", job);
					if (th) {
						SDL_DetachThread(th);
						ok = true;
					} else {
						ok = SDL_SavePNG(s, sShotPath);
						SDL_DestroySurface(s);
						SDL_free(job);
					}
				} else {
					ok = SDL_SavePNG(s, sShotPath);
					SDL_DestroySurface(s);
				}
#else
				ok = SDL_SavePNG(s, sShotPath);
				SDL_DestroySurface(s);
#endif
			}
		}
		sShotResult = ok ? 1 : -1;
		sShotPath[0] = 0;
		sShotArea[2] = 0;
	}
#if PORT_GALLERY
	// Render camera flash & "Screenshot saved to" banner AFTER readback so rapid F2 presses never capture the flash.
	if (sPostShotOverlay) {
		sPostShotOverlay();
		setAdditive(false);
		flush();
	}
#endif
	Uint64 from = SDL_GetTicksNS();
	SDL_RenderPresent(sRenderer);
	sPresentMs = (SDL_GetTicksNS() - from) / 1e6f;
	drawCalls = drawCallsLive;
	sTris = sTrisLive;
	sTrisLive = 0;
}

// The menus have a 400x240 picture side (the logo, and what's selected) and a 320x240 sign side. A wide
// window sets them side by side so the logo stays large beside the signs; a squarer one stacks them.
struct MenuLayout {
	float picScale, picX, picY;
	float signScale, signX, signY;
};

static MenuLayout menuLayout() {
	MenuLayout m;
	const float ux = sSafeL, uy = sSafeT;
	const float uw = SDL_max(1.0f, sWinW - sSafeL - sSafeR);
	const float uh = SDL_max(1.0f, sWinH - sSafeT - sSafeB);
	const float asp = uh > 0 ? uw / uh : 16.0f / 9.0f;
	if (asp >= 1.25f) {
		const float t = SDL_clamp((asp - 1.25f) / 0.45f, 0.0f, 1.0f);
		const float kPic = 0.80f + 0.10f * t, kGap = 6.0f + 2.0f * t;
		const float kW = 400.0f * kPic + 320.0f + kGap, kH = 240.0f;
		const float a = uw / kW, b = uh / kH;
		const float u = (a < b ? a : b) * SDL_clamp(sMenuUiScale, 0.72f, 1.0f);
		const float x = ux + (uw - kW * u) * 0.5f, y = uy + (uh - kH * u) * 0.5f;
		m = {u * kPic, x, y + (240.0f - 240.0f * kPic) * 0.5f * u, u, x + (400.0f * kPic + kGap) * u, y};
	} else {
		const float availH = asp > 0 ? 320.0f / asp : 568.0f;
		const float kPic = SDL_clamp((availH - 252.0f) / 240.0f, 0.66f, 0.80f);
		const float kGap = 4.0f;
		const float kW = 328.0f, kH = 240.0f * kPic + kGap + 240.0f + 12.0f;
		const float a = uw / kW, b = uh / kH;
		const float u = (a < b ? a : b) * SDL_clamp(sMenuUiScale, 0.72f, 1.0f);
		const float blockH = (240.0f * kPic + kGap + 240.0f) * u;
		const float y = uy + (uh - blockH) * 0.5f;
		const float cx = ux + uw * 0.5f;
		m = {u * kPic, cx - 200.0f * u * kPic, y, u, cx - 160.0f * u, y + (240.0f * kPic + kGap) * u};
	}
	return m;
}

// A side's slide-in and its long lists stay within that side. Bleed preserves focus rings & outlines.
static SDL_Rect sBaseClip;
static bool sHasBaseClip;

static void clipTo(float x, float y, float w, float h, float bleed = 0) {
	SDL_Rect r = {(int)floorf(x - bleed), (int)floorf(y - bleed), (int)ceilf(w + bleed * 2), (int)ceilf(h + bleed * 2)};
	sBaseClip = r;
	sHasBaseClip = true;
	sClipX0 = SDL_max((float)r.x, 0.0f);
	sClipY0 = SDL_max((float)r.y, 0.0f);
	sClipX1 = SDL_min((float)(r.x + r.w), sWinW);
	sClipY1 = SDL_min((float)(r.y + r.h), sWinH);
}

static void clipToWindow() {
	sHasBaseClip = false;
	sClipX0 = sClipY0 = 0;
	sClipX1 = sWinW;
	sClipY1 = sWinH;
}

bool beginTop(int eye) {
	if (eye != 0) return false;
	setAdditive(false);
	MenuLayout m = menuLayout();
	sScale = m.picScale;
	sOx = m.picX;
	sOy = m.picY;
	sShaking = sMenuShake;
	clipTo(m.picX, m.picY, 400 * m.picScale, 240 * m.picScale, 6.0f * m.picScale);
	return true;
}

void requestShotArea(const char* path, float x, float y, float w, float h) {
	MenuLayout m = menuLayout();
	sShotArea[0] = (m.picX + x * m.picScale) / sWinW;
	sShotArea[1] = (m.picY + y * m.picScale) / sWinH;
	sShotArea[2] = w * m.picScale / sWinW;
	sShotArea[3] = h * m.picScale / sWinH;
	sShotResult = 0;
	requestShot(path);
}

int shotResult() {
	const int r = sShotResult;
	sShotResult = 0;
	return r;
}

void beginBottom() {
	setAdditive(false);
	MenuLayout m = menuLayout();
	sScale = m.signScale;
	sOx = m.signX;
	sOy = m.signY;
	sShaking = sMenuShake;
	clipTo(m.signX, m.signY, 320 * m.signScale, 240 * m.signScale, 6.0f * m.signScale);
}

void windowArea(float* x, float* y, float* w, float* h) {
	MenuLayout m = menuLayout();
	*x = (sSafeL - m.signX) / m.signScale;
	*y = (sSafeT - m.signY) / m.signScale;
	*w = SDL_max(1.0f, sWinW - sSafeL - sSafeR) / m.signScale;
	*h = SDL_max(1.0f, sWinH - sSafeT - sSafeB) / m.signScale;
}

void topToCorner(float x, float y, float* cx, float* cy) {
	MenuLayout m = menuLayout();
	*cx = (m.picX + x * m.picScale - m.signX) / m.signScale;
	*cy = (m.picY + y * m.picScale - m.signY) / m.signScale;
}

void signToTop(float sx, float sy, float* tx, float* ty) {
	MenuLayout m = menuLayout();
	*tx = (m.signX + sx * m.signScale - m.picX) / m.picScale;
	*ty = (m.signY + sy * m.signScale - m.picY) / m.picScale;
}

void beginCorner() {
	MenuLayout m = menuLayout();
	setAdditive(false);
	flush();
	clipToWindow();
	sScale = m.signScale;
	sOx = m.signX;
	sOy = m.signY;
	sShaking = sMenuShake;
}

}  // namespace gfx

float gFieldW = 427, gFieldH = 240;

namespace gfx {
// Dynamic stage: scales smoothly across every aspect ratio from ultrawide (21:9+) through landscape (16:9),
// tablet/square (4:3, 1:1), and portrait (9:16..9:21) without snapping between fixed resolution presets.
void fieldFor(float a, float* w, float* h) {
	if (a <= 0.01f) a = 16.0f / 9.0f;
	if (a >= 16.0f / 9.0f) {
		*h = 240.0f;
		*w = SDL_clamp(240.0f * a, 427.0f, 560.0f);
	} else if (a >= 1.0f) {
		*w = 427.0f;
		*h = 427.0f / a;
	} else {
		const float t = SDL_clamp((a - 9.0f / 16.0f) / (1.0f - 9.0f / 16.0f), 0.0f, 1.0f);
		*w = 240.0f + (427.0f - 240.0f) * t;
		*h = *w / a;
	}
}

float fieldHeadroomFor(float pixelH) {
#if !PORT_ANDROID && !PORT_WEB
	if (pixelH <= 900.0f) return 1.0f;
	if (pixelH <= 1080.0f) return 1.0f + 0.08f * ((pixelH - 900.0f) / 180.0f);
	if (pixelH <= 1440.0f) return 1.08f + 0.26f * ((pixelH - 1080.0f) / 360.0f);
	return 1.34f + 0.22f * SDL_clamp((pixelH - 1440.0f) / 720.0f, 0.0f, 1.0f);
#else
	(void)pixelH;
	return 1.0f;
#endif
}

static void updateField() {
	const float uw = SDL_max(1.0f, sWinW - sSafeL - sSafeR);
	const float uh = SDL_max(1.0f, sWinH - sSafeT - sSafeB);
	fieldFor(uh > 0 ? uw / uh : 16.0f / 9, &gFieldW, &gFieldH);
	const float physH = uh / SDL_max(0.25f, sRenderScale);
	const float hr = (uw >= uh) ? fieldHeadroomFor(physH) : 1.0f;
	gFieldW *= hr;
	gFieldH *= hr;
}

static inline float fieldUnit() {
	updateField();
	const float uw = SDL_max(1.0f, sWinW - sSafeL - sSafeR);
	const float uh = SDL_max(1.0f, sWinH - sSafeT - sSafeB);
	float a = uw / kFieldW, b = uh / kFieldH;
	return a < b ? a : b;
}

void beginField() {
	setAdditive(false);
	flush();
	clipToWindow();
	sScale = fieldUnit();
	const float uw = SDL_max(1.0f, sWinW - sSafeL - sSafeR);
	const float uh = SDL_max(1.0f, sWinH - sSafeT - sSafeB);
	sOx = sSafeL + (uw - kFieldW * sScale) * 0.5f;
	sOy = sSafeT + (uh - kFieldH * sScale) * 0.5f;
	sShaking = true;
}

void windowToGame(float wx, float wy, bool field, int* tx, int* ty) {
	float s, ox, oy;
	if (field) {
		s = fieldUnit();
		const float uw = SDL_max(1.0f, sWinW - sSafeL - sSafeR);
		const float uh = SDL_max(1.0f, sWinH - sSafeT - sSafeB);
		ox = sSafeL + (uw - kFieldW * s) * 0.5f;
		oy = sSafeT + (uh - kFieldH * s) * 0.5f;
	} else {
		MenuLayout m = menuLayout();
		s = m.signScale;
		ox = m.signX;
		oy = m.signY;
	}
	*tx = (int)((wx - ox) / s);
	*ty = (int)((wy - oy) / s);
}

static inline SDL_FColor fcolor(u32 c) {
	return {(c & 255) / 255.0f, ((c >> 8) & 255) / 255.0f, ((c >> 16) & 255) / 255.0f, ((c >> 24) & 255) / 255.0f};
}

void toScreen(float x, float y, float* sx, float* sy) {
	float ox, oy;
	getOffset(&ox, &oy);
	*sx = (x + ox) * sScale + sOx;
	*sy = (y + oy) * sScale + sOy;
}

float viewScale() { return sScale; }

void setClip(float x, float y, float w, float h) {
	float sx, sy;
	toScreen(x, y, &sx, &sy);
	const float x0 = floorf(sx), y0 = floorf(sy);
	const float x1 = ceilf(sx + w * sScale), y1 = ceilf(sy + h * sScale);
	const float bx0 = sHasBaseClip ? SDL_max((float)sBaseClip.x, 0.0f) : 0.0f;
	const float by0 = sHasBaseClip ? SDL_max((float)sBaseClip.y, 0.0f) : 0.0f;
	const float bx1 = sHasBaseClip ? SDL_min((float)(sBaseClip.x + sBaseClip.w), sWinW) : sWinW;
	const float by1 = sHasBaseClip ? SDL_min((float)(sBaseClip.y + sBaseClip.h), sWinH) : sWinH;
	sClipX0 = SDL_max(x0, bx0);
	sClipY0 = SDL_max(y0, by0);
	sClipX1 = SDL_min(x1, bx1);
	sClipY1 = SDL_min(y1, by1);
}

void clearClip() {
	if (sHasBaseClip) {
		sClipX0 = SDL_max((float)sBaseClip.x, 0.0f);
		sClipY0 = SDL_max((float)sBaseClip.y, 0.0f);
		sClipX1 = SDL_min((float)(sBaseClip.x + sBaseClip.w), sWinW);
		sClipY1 = SDL_min((float)(sBaseClip.y + sBaseClip.h), sWinH);
	} else {
		sClipX0 = sClipY0 = 0;
		sClipX1 = sWinW;
		sClipY1 = sWinH;
	}
}

int fontImageCount() { return (int)(sizeof(kRectsFont) / sizeof(kRectsFont[0])); }

static void quad(SDL_Texture* tex, const SheetRect& r, float tw, float th, const float xs[4], const float ys[4], u32 color) {
	SDL_FColor c = fcolor(color);
	float u0 = r.x / tw, v0 = r.y / th, u1 = (r.x + r.w) / tw, v1 = (r.y + r.h) / th;
	// Screen-space UV clipping trims every upright quad cleanly against sClipX0..sClipY1 on all renderers
	// without depending on mobile GPU glScissor / vkCmdSetScissor orientation state.
	if (xs[0] == xs[3] && xs[1] == xs[2] && ys[0] == ys[1] && ys[2] == ys[3] && xs[0] < xs[1] && ys[0] < ys[2]) {
		float x0 = xs[0], x1 = xs[1], y0 = ys[0], y1 = ys[2];
		float cx0 = SDL_max(x0, sClipX0), cx1 = SDL_min(x1, sClipX1), cy0 = SDL_max(y0, sClipY0), cy1 = SDL_min(y1, sClipY1);
		if (cx0 >= cx1 || cy0 >= cy1) return;
		const float du = (u1 - u0) / (x1 - x0), dv = (v1 - v0) / (y1 - y0);
		const float nu0 = u0 + (cx0 - x0) * du, nu1 = u0 + (cx1 - x0) * du, nv0 = v0 + (cy0 - y0) * dv, nv1 = v0 + (cy1 - y0) * dv;
		SDL_Vertex a = {{cx0, cy0}, c, {nu0, nv0}}, b = {{cx1, cy0}, c, {nu1, nv0}};
		SDL_Vertex d = {{cx1, cy1}, c, {nu1, nv1}}, e = {{cx0, cy1}, c, {nu0, nv1}};
		SDL_Vertex v[6] = {a, b, d, a, d, e};
		if (SDL_Vertex* at = reserveTris(tex, 6)) SDL_memcpy(at, v, 6 * sizeof(SDL_Vertex));
		return;
	}
	SDL_Vertex a = {{xs[0], ys[0]}, c, {u0, v0}}, b = {{xs[1], ys[1]}, c, {u1, v0}};
	SDL_Vertex d = {{xs[2], ys[2]}, c, {u1, v1}}, e = {{xs[3], ys[3]}, c, {u0, v1}};
	SDL_Vertex v[6] = {a, b, d, a, d, e};
	pushTris(tex, v, 6);
}

void sprite(SheetId sheet, int idx, float x, float y, float sx, float sy, float rot, u32 color) {
	const Sheet& s = sSheets[sheet];
	if (!s.tex) return;
	const SheetRect& r = s.rects[idx];
	float hw = r.lw * sx * 0.5f, hh = r.lh * sy * 0.5f;
	float c = 1, n = 0;
	if (rot != 0) {
		c = SDL_cosf(rot);
		n = SDL_sinf(rot);
	}
	float px, py;
	toScreen(x, y, &px, &py);
	float xs[4], ys[4];
	const float lx[4] = {-hw, hw, hw, -hw}, ly[4] = {-hh, -hh, hh, hh};
	for (int i = 0; i < 4; i++) {
		xs[i] = px + (lx[i] * c - ly[i] * n) * sScale;
		ys[i] = py + (lx[i] * n + ly[i] * c) * sScale;
	}
	quad(s.tex, r, s.w, s.h, xs, ys, color);
}

void image(SheetId sheet, int idx, float x, float y, float w, float h, u32 color) {
	const Sheet& s = sSheets[sheet];
	if (!s.tex) return;
	float x0, y0;
	toScreen(x, y, &x0, &y0);
	float x1 = x0 + w * sScale, y1 = y0 + h * sScale;
	const float xs[4] = {x0, x1, x1, x0}, ys[4] = {y0, y0, y1, y1};
	quad(s.tex, s.rects[idx], s.w, s.h, xs, ys, color);
}

void imagePart(SheetId sheet, int idx, float x, float y, float w, float h, float u0, float v0, float u1, float v1, u32 color) {
	const Sheet& s = sSheets[sheet];
	if (!s.tex) return;
	const SheetRect& r = s.rects[idx];
	const SheetRect part = {r.x + r.w * u0, r.y + r.h * v0, r.w * (u1 - u0), r.h * (v1 - v0), r.lw, r.lh};
	float x0, y0;
	toScreen(x, y, &x0, &y0);
	float x1 = x0 + w * sScale, y1 = y0 + h * sScale;
	const float xs[4] = {x0, x1, x1, x0}, ys[4] = {y0, y0, y1, y1};
	quad(s.tex, part, s.w, s.h, xs, ys, color);
}

#if PORT_GALLERY
void drawExternal(void* tex, float x, float y, float w, float h, float u0, float v0, float u1, float v1, u32 color) {
	if (!tex || w <= 0.0f || h <= 0.0f) return;
	float x0, y0;
	toScreen(x, y, &x0, &y0);
	float x1 = x0 + w * sScale, y1 = y0 + h * sScale;
	const float rw = x1 - x0, rh = y1 - y0;
	if (rw <= 0.0f || rh <= 0.0f) return;
	// Clip quad and proportionally remap UVs so zoomed screenshots never drop triangles.
	const float cx0 = SDL_max(x0, sClipX0), cy0 = SDL_max(y0, sClipY0);
	const float cx1 = SDL_min(x1, sClipX1), cy1 = SDL_min(y1, sClipY1);
	if (cx0 >= cx1 || cy0 >= cy1) return;
	const float nu0 = u0 + (u1 - u0) * ((cx0 - x0) / rw);
	const float nu1 = u0 + (u1 - u0) * ((cx1 - x0) / rw);
	const float nv0 = v0 + (v1 - v0) * ((cy0 - y0) / rh);
	const float nv1 = v0 + (v1 - v0) * ((cy1 - y0) / rh);
	const SDL_FColor c = fcolor(color);
	SDL_Vertex v[6] = {
		{{cx0, cy0}, c, {nu0, nv0}},
		{{cx1, cy0}, c, {nu1, nv0}},
		{{cx1, cy1}, c, {nu1, nv1}},
		{{cx0, cy0}, c, {nu0, nv0}},
		{{cx1, cy1}, c, {nu1, nv1}},
		{{cx0, cy1}, c, {nu0, nv1}},
	};
	if (SDL_Vertex* at = reserveTris((SDL_Texture*)tex, 6)) SDL_memcpy(at, v, 6 * sizeof(SDL_Vertex));
}
#endif

void rect(float x, float y, float w, float h, u32 color) {
	float x0, y0;
	toScreen(x, y, &x0, &y0);
	float x1 = x0 + w * sScale, y1 = y0 + h * sScale;
	x0 = SDL_max(x0, sClipX0);
	y0 = SDL_max(y0, sClipY0);
	x1 = SDL_min(x1, sClipX1);
	y1 = SDL_min(y1, sClipY1);
	if (x0 >= x1 || y0 >= y1) return;
	SDL_FColor c = fcolor(color);
	SDL_Vertex a = {{x0, y0}, c, {0, 0}}, b = {{x1, y0}, c, {0, 0}}, d = {{x1, y1}, c, {0, 0}}, e = {{x0, y1}, c, {0, 0}};
	SDL_Vertex v[6] = {a, b, d, a, d, e};
	if (SDL_Vertex* at = reserveTris(nullptr, 6)) SDL_memcpy(at, v, 6 * sizeof(SDL_Vertex));
}

void tri(float x0, float y0, u32 c0, float x1, float y1, u32 c1, float x2, float y2, u32 c2) {
	SDL_Vertex v[3];
	toScreen(x0, y0, &v[0].position.x, &v[0].position.y);
	toScreen(x1, y1, &v[1].position.x, &v[1].position.y);
	toScreen(x2, y2, &v[2].position.x, &v[2].position.y);
	v[0].color = fcolor(c0);
	v[1].color = fcolor(c1);
	v[2].color = fcolor(c2);
	v[0].tex_coord = v[1].tex_coord = v[2].tex_coord = {0, 0};
	pushTris(nullptr, v, 3);
}

// One board fills the whole window, whatever its shape, behind everything else.
void drawBackdrop(u32 tint) {
	setAdditive(false);
	const Sheet& s = sSheets[SHEET_BOARD];
	if (gSave.highContrast) {
		flush();
		SDL_SetRenderDrawColor(sRenderer, 16, 16, 20, 255);
		SDL_RenderClear(sRenderer);
		return;
	}
	if (!s.tex) return;
	float a = sWinW / s.w, b = sWinH / s.h, k = a > b ? a : b;
	float w = s.w * k, h = s.h * k;
	flush();
	// A plain opaque copy: the biggest draw of the frame, and much the cheapest this way on the Software renderer.
	SDL_FRect to = {(sWinW - w) * 0.5f, (sWinH - h) * 0.5f, w, h};
	SDL_SetTextureBlendMode(s.tex, SDL_BLENDMODE_NONE);
	u8 tr = tint & 255, tg = (tint >> 8) & 255, tb = (tint >> 16) & 255;
	if (sHdrActive) {
		const float blk = SDL_clamp(0.72f + (gSave.hdrBlacks / 100.0f) * 0.42f, 0.65f, 1.18f);
		tr = (u8)SDL_clamp(tr * blk, 0.0f, 255.0f);
		tg = (u8)SDL_clamp(tg * blk, 0.0f, 255.0f);
		tb = (u8)SDL_clamp(tb * blk, 0.0f, 255.0f);
	}
	SDL_SetTextureColorMod(s.tex, tr, tg, tb);
	SDL_RenderTexture(sRenderer, s.tex, nullptr, &to);
	SDL_SetTextureColorMod(s.tex, 255, 255, 255);
	SDL_SetTextureBlendMode(s.tex, SDL_BLENDMODE_BLEND);
	drawCallsLive++;
}

void fadeAll(float alpha) {
	setAdditive(false);
	flush();
	clipToWindow();
	SDL_FColor c = {0, 0, 0, alpha};
	SDL_Vertex a = {{0, 0}, c, {0, 0}}, b = {{sWinW, 0}, c, {0, 0}}, d = {{sWinW, sWinH}, c, {0, 0}}, e = {{0, sWinH}, c, {0, 0}};
	SDL_Vertex v[6] = {a, b, d, a, d, e};
	pushTris(nullptr, v, 6);
}
}  // namespace gfx

