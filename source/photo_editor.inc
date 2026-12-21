// Desktop-exclusive (Windows & Linux) Built-in Screenshot Photo Editor. Included by source/main.cpp under #if PORT_GALLERY.
#if PORT_GALLERY
#include <algorithm>
#include <vector>
#include "photo_io.h"

enum PhotoTool { PT_CROP = 0, PT_MARKUP = 1, PT_FILTERS = 2, PT_COLOR = 3 };
enum MarkupKind { MK_PENCIL = 0, MK_HIGHLIGHT = 1, MK_ERASER = 2, MK_LINE = 3, MK_ARROW = 4, MK_BOX = 5 };

struct PhotoParams {
	float cx0 = 0.0f, cy0 = 0.0f, cx1 = 1.0f, cy1 = 1.0f;
	int rot90 = 0;  // 0..3 clockwise
	bool flipH = false, flipV = false;
	int filterId = 0;  // 0..10
	// 12 color sliders (-100..+100)
	float sliders[12] = {};
	bool stampOn = false;
	bool showHist = false;
};

static const char* const kSliderNames[12] = {
	"Saturation", "Contrast", "Brightness", "Whites",
	"Blacks", "Highlights", "Hue", "Temperature",
	"Vibrance", "Exposure", "Vignette", "Lightness"
};

static const char* const kFilterNames[11] = {
	"None", "B&W", "Sepia", "Pop", "Cinematic", "Warm Sunset",
	"Cool Arcade", "High Contrast", "Vivid", "Retro", "Soft Pastel"
};

static const char* const kMarkupColorsName[4] = {"Black", "Red", "Blue", "Yellow"};
static const u32 kMarkupColors[4] = {
	0xFF141414u,  // Black
	0xFF3539E5u,  // Red (ABGR)
	0xFFE5881Eu,  // Blue (ABGR)
	0xFF35D8FDu,  // Yellow (ABGR)
};

struct MarkupPt { float u, v; };
struct MarkupStroke {
	int kind = MK_PENCIL;
	int colorIdx = 1;
	float size = 6.0f;  // normalized to 1000px image width
	std::vector<MarkupPt> pts;
};

struct EditorSnap {
	PhotoParams params;
	std::vector<MarkupStroke> strokes;
};

static char sEdPath[512];
static char sEdStem[128];
static photo_io::ImageRGBA16 sEdSrcFull;
static photo_io::ImageRGBA16 sEdSrcProxy;
static photo_io::ImageRGBA16 sEdBakedProxy;
static std::vector<uint8_t> sEdPreviewRGBA;
static void* sEdPreviewTex = nullptr;
static void* sEdOrigTex = nullptr;
static int sEdPrevW = 0, sEdPrevH = 0;
static bool sEdDirty = true;

static PhotoParams sEdParams;
static std::vector<MarkupStroke> sEdStrokes;
static std::vector<EditorSnap> sEdUndo;
static std::vector<EditorSnap> sEdRedo;
static constexpr size_t kEdMaxUndo = 32;

static int sEdTool = PT_CROP;
static int sEdAspect = 0;  // 0 Free, 1 16:9, 2 4:3, 3 1:1, 4 9:16
static int sEdMarkupKind = MK_PENCIL;
static int sEdColorIdx = 1;
static float sEdBrushSize = 8.0f;
static float sEdColorScroll = 0.0f;

static float sEdZoom = 1.0f;
static float sEdPanX = 0.0f, sEdPanY = 0.0f;
static bool sEdPanning = false;
static float sEdPanStartX = 0.0f, sEdPanStartY = 0.0f;
static float sEdPanOrigX = 0.0f, sEdPanOrigY = 0.0f;

static int sEdCropDrag = -1;  // 0 TL, 1 TR, 2 BL, 3 BR, 4 Move
static float sEdDragStartU = 0.0f, sEdDragStartV = 0.0f;
static PhotoParams sEdDragOrigParams;
static bool sEdDrawingStroke = false;
static int sEdActiveSlider = -1;
static float sEdLastSliderClickT = 0.0f;
static int sEdLastSliderIdx = -1;
static bool sEdCompareHeld = false;
static bool sEdWaitingSliderSnap = false;
static bool sEdWaitingCropSnap = false;

static bool sEdSaveModal = false;
static bool sEdExportModal = false;
static bool sEdHdr16 = false;
static int sEdExpFmt = photo_io::FMT_PNG;
static int sEdExpRes = 0;  // 0 Orig, 1 4K, 2 1440p, 3 1080p, 4 720p, 5 50%
static int sEdExpComp = 35;
static size_t sEdExpEstBytes = 0;
static bool sEdExpEstDirty = true;
static bool sEdAwaitingDialog = false;

static float sEdToastT = 0.0f;
static char sEdToast[128];
static int sEdHist[3][64];
static int sEdClipLow = 0, sEdClipHigh = 0;
static float sEdHoverX = -999.0f, sEdHoverY = -999.0f;
static const char* sEdTooltip = nullptr;
static float sEdTipX = 0.0f, sEdTipY = 0.0f;

static void edToast(const char* msg) {
	snprintf(sEdToast, sizeof sEdToast, "%s", msg ? msg : "");
	sEdToastT = 2.6f;
}

static void edPushUndo() {
	if (sEdUndo.size() >= kEdMaxUndo) sEdUndo.erase(sEdUndo.begin());
	sEdUndo.push_back({sEdParams, sEdStrokes});
	sEdRedo.clear();
}

static void edDoUndo() {
	if (sEdUndo.empty()) return;
	sEdRedo.push_back({sEdParams, sEdStrokes});
	const EditorSnap snap = sEdUndo.back();
	sEdUndo.pop_back();
	sEdParams = snap.params;
	sEdStrokes = snap.strokes;
	sEdDirty = true;
	sEdExpEstDirty = true;
	audio::click(0.45f);
}

static void edDoRedo() {
	if (sEdRedo.empty()) return;
	sEdUndo.push_back({sEdParams, sEdStrokes});
	const EditorSnap snap = sEdRedo.back();
	sEdRedo.pop_back();
	sEdParams = snap.params;
	sEdStrokes = snap.strokes;
	sEdDirty = true;
	sEdExpEstDirty = true;
	audio::click(0.45f);
}

static void edResetAll() {
	edPushUndo();
	const bool keepHist = sEdParams.showHist;
	sEdParams = {};
	sEdParams.showHist = keepHist;
	sEdStrokes.clear();
	sEdZoom = 1.0f;
	sEdPanX = sEdPanY = 0.0f;
	sEdDirty = true;
	sEdExpEstDirty = true;
	edToast("Reset all edits");
	audio::click(0.55f);
}

// ---------------------------------------------------------------- Image processing pipeline
static void edTransformGeo(const photo_io::ImageRGBA16& src, int rot90, bool flipH, bool flipV, photo_io::ImageRGBA16* out) {
	const int r = rot90 & 3;
	const bool swap = (r == 1 || r == 3);
	const int dw = swap ? src.h : src.w;
	const int dh = swap ? src.w : src.h;
	out->w = dw;
	out->h = dh;
	out->px.resize((size_t)dw * (size_t)dh * 4);
	for (int y = 0; y < dh; y++) {
		for (int x = 0; x < dw; x++) {
			int tx = flipH ? (dw - 1 - x) : x;
			int ty = flipV ? (dh - 1 - y) : y;
			int sx = 0, sy = 0;
			if (r == 0) { sx = tx; sy = ty; }
			else if (r == 1) { sx = ty; sy = src.h - 1 - tx; }
			else if (r == 2) { sx = src.w - 1 - tx; sy = src.h - 1 - ty; }
			else { sx = src.w - 1 - ty; sy = tx; }
			const size_t si = ((size_t)sy * src.w + sx) * 4;
			const size_t di = ((size_t)y * dw + x) * 4;
			memcpy(out->px.data() + di, src.px.data() + si, 8);
		}
	}
}

static void edCropImage(const photo_io::ImageRGBA16& src, float cx0, float cy0, float cx1, float cy1, photo_io::ImageRGBA16* out) {
	const int x0 = std::max(0, std::min(src.w - 1, (int)std::lround(std::min(cx0, cx1) * src.w)));
	const int y0 = std::max(0, std::min(src.h - 1, (int)std::lround(std::min(cy0, cy1) * src.h)));
	const int x1 = std::max(x0 + 1, std::min(src.w, (int)std::lround(std::max(cx0, cx1) * src.w)));
	const int y1 = std::max(y0 + 1, std::min(src.h, (int)std::lround(std::max(cy0, cy1) * src.h)));
	const int dw = x1 - x0, dh = y1 - y0;
	out->w = dw;
	out->h = dh;
	out->px.resize((size_t)dw * (size_t)dh * 4);
	for (int y = 0; y < dh; y++) {
		memcpy(out->px.data() + (size_t)y * dw * 4, src.px.data() + ((size_t)(y0 + y) * src.w + x0) * 4, (size_t)dw * 8);
	}
}

static void edApplyFilterPixel(int f, float& r, float& g, float& b) {
	if (f == 0) return;
	const float lum = 0.2126f * r + 0.7152f * g + 0.0722f * b;
	switch (f) {
		case 1:  // B&W
			r = g = b = lum;
			break;
		case 2: {  // Sepia
			const float nr = r * 0.393f + g * 0.769f + b * 0.189f;
			const float ng = r * 0.349f + g * 0.686f + b * 0.168f;
			const float nb = r * 0.272f + g * 0.534f + b * 0.131f;
			r = nr; g = ng; b = nb;
			break;
		}
		case 3:  // Pop
			r = lum + (r - lum) * 1.42f;
			g = lum + (g - lum) * 1.42f;
			b = lum + (b - lum) * 1.42f;
			r = (r - 0.5f) * 1.18f + 0.5f;
			g = (g - 0.5f) * 1.18f + 0.5f;
			b = (b - 0.5f) * 1.18f + 0.5f;
			break;
		case 4:  // Cinematic (cool shadows, warm highlights)
			r = (r - 0.5f) * 1.16f + 0.5f + lum * 0.07f - (1.0f - lum) * 0.05f;
			g = (g - 0.5f) * 1.10f + 0.5f;
			b = (b - 0.5f) * 1.16f + 0.5f + (1.0f - lum) * 0.09f - lum * 0.06f;
			break;
		case 5:  // Warm Sunset
			r = r * 1.12f + 0.04f;
			g = g * 0.98f + 0.01f;
			b = b * 0.80f;
			break;
		case 6:  // Cool Arcade
			r = r * 0.86f;
			g = g * 1.02f + 0.02f;
			b = b * 1.18f + 0.05f;
			break;
		case 7:  // High Contrast
			r = (r - 0.5f) * 1.45f + 0.5f;
			g = (g - 0.5f) * 1.45f + 0.5f;
			b = (b - 0.5f) * 1.45f + 0.5f;
			break;
		case 8:  // Vivid
			r = lum + (r - lum) * 1.55f;
			g = lum + (g - lum) * 1.55f;
			b = lum + (b - lum) * 1.55f;
			break;
		case 9:  // Retro
			r = r * 0.92f + 0.08f;
			g = g * 0.88f + 0.07f;
			b = b * 0.74f + 0.08f;
			r = lum + (r - lum) * 0.75f;
			g = lum + (g - lum) * 0.75f;
			b = lum + (b - lum) * 0.75f;
			break;
		case 10:  // Soft Pastel
			r = r * 0.78f + 0.18f;
			g = g * 0.78f + 0.18f;
			b = b * 0.78f + 0.19f;
			break;
	}
}

static void edApplyColorGrading(photo_io::ImageRGBA16* img, const PhotoParams& p) {
	if (!img || img->w <= 0 || img->h <= 0) return;
	const float sat = 1.0f + p.sliders[0] / 100.0f;
	const float con = 1.0f + p.sliders[1] / 100.0f;
	const float bri = p.sliders[2] / 100.0f * 0.45f;
	const float whi = p.sliders[3] / 100.0f * 0.35f;
	const float blk = p.sliders[4] / 100.0f * 0.35f;
	const float hi = p.sliders[5] / 100.0f * 0.35f;
	const float hueRad = (p.sliders[6] / 100.0f) * 3.14159265f;
	const float temp = p.sliders[7] / 100.0f * 0.28f;
	const float vib = p.sliders[8] / 100.0f;
	const float expMul = std::pow(2.0f, p.sliders[9] / 100.0f * 2.0f);
	const float vig = p.sliders[10] / 100.0f;
	const float lgt = p.sliders[11] / 100.0f * 0.40f;

	const float cosH = std::cos(hueRad), sinH = std::sin(hueRad);
	const float hueOn = fabsf(hueRad) > 0.001f;
	const float invW = 1.0f / (float)img->w;
	const float invH = 1.0f / (float)img->h;
	for (int y = 0; y < img->h; y++) {
		const float ny = (y + 0.5f) * invH - 0.5f;
		for (int x = 0; x < img->w; x++) {
			uint16_t* px = img->px.data() + ((size_t)y * img->w + x) * 4;
			float r = px[0] / 65535.0f;
			float g = px[1] / 65535.0f;
			float b = px[2] / 65535.0f;

			// Exposure + Brightness + Lightness
			r = r * expMul + bri + lgt;
			g = g * expMul + bri + lgt;
			b = b * expMul + bri + lgt;

			// Temperature
			r += temp;
			b -= temp;

			// Tone adjustments (Whites, Blacks, Highlights)
			const float lum0 = clampf(0.2126f * r + 0.7152f * g + 0.0722f * b, 0.0f, 1.0f);
			const float wMask = lum0 * lum0;
			const float bMask = (1.0f - lum0) * (1.0f - lum0);
			const float hMask = clampf((lum0 - 0.45f) / 0.55f, 0.0f, 1.0f);
			const float tone = whi * wMask + blk * bMask + hi * hMask;
			r += tone; g += tone; b += tone;

			// Contrast
			r = (r - 0.5f) * con + 0.5f;
			g = (g - 0.5f) * con + 0.5f;
			b = (b - 0.5f) * con + 0.5f;

			// Hue rotation
			if (hueOn) {
				const float k = 1.0f / 3.0f;
				const float sq = 0.57735027f * sinH;
				const float m0 = cosH + (1.0f - cosH) * k;
				const float m1 = k * (1.0f - cosH) - sq;
				const float m2 = k * (1.0f - cosH) + sq;
				const float nr = r * m0 + g * m1 + b * m2;
				const float ng = r * m2 + g * m0 + b * m1;
				const float nb = r * m1 + g * m2 + b * m0;
				r = nr; g = ng; b = nb;
			}

			// Saturation & Vibrance
			const float lum1 = 0.2126f * r + 0.7152f * g + 0.0722f * b;
			const float maxC = std::max({r, g, b});
			const float minC = std::min({r, g, b});
			const float curSat = maxC - minC;
			const float sMul = sat + vib * (1.0f - curSat);
			r = lum1 + (r - lum1) * sMul;
			g = lum1 + (g - lum1) * sMul;
			b = lum1 + (b - lum1) * sMul;

			// Preset filter
			edApplyFilterPixel(p.filterId, r, g, b);

			// Radial Vignette
			if (fabsf(vig) > 0.001f) {
				const float nx = (x + 0.5f) * invW - 0.5f;
				const float d2 = (nx * nx + ny * ny) * 2.2f;
				const float vMul = clampf(1.0f - vig * d2, 0.0f, 1.8f);
				r *= vMul; g *= vMul; b *= vMul;
			}

			px[0] = (uint16_t)(clampf(r, 0.0f, 1.0f) * 65535.0f + 0.5f);
			px[1] = (uint16_t)(clampf(g, 0.0f, 1.0f) * 65535.0f + 0.5f);
			px[2] = (uint16_t)(clampf(b, 0.0f, 1.0f) * 65535.0f + 0.5f);
		}
	}
}

// Separate transparent RGBA markup layer so erasing never damages the screenshot underneath.
static void edDrawDisc(uint8_t* layer, int w, int h, float cx, float cy, float rad, uint8_t cr, uint8_t cg, uint8_t cb, uint8_t ca, bool erase) {
	const int x0 = std::max(0, (int)floorf(cx - rad));
	const int x1 = std::min(w - 1, (int)ceilf(cx + rad));
	const int y0 = std::max(0, (int)floorf(cy - rad));
	const int y1 = std::min(h - 1, (int)ceilf(cy + rad));
	const float r2 = rad * rad;
	for (int y = y0; y <= y1; y++) {
		const float dy = y - cy;
		for (int x = x0; x <= x1; x++) {
			const float dx = x - cx;
			if (dx * dx + dy * dy > r2) continue;
			uint8_t* p = layer + ((size_t)y * w + x) * 4;
			if (erase) {
				p[0] = p[1] = p[2] = p[3] = 0;
			} else {
				const float sa = ca / 255.0f;
				const float da = p[3] / 255.0f;
				const float oa = sa + da * (1.0f - sa);
				if (oa > 0.001f) {
					p[0] = (uint8_t)((cr * sa + p[0] * da * (1.0f - sa)) / oa);
					p[1] = (uint8_t)((cg * sa + p[1] * da * (1.0f - sa)) / oa);
					p[2] = (uint8_t)((cb * sa + p[2] * da * (1.0f - sa)) / oa);
					p[3] = (uint8_t)(oa * 255.0f);
				}
			}
		}
	}
}

static void edDrawSeg(uint8_t* layer, int w, int h, float x0, float y0, float x1, float y1, float rad, uint8_t cr, uint8_t cg, uint8_t cb, uint8_t ca, bool erase) {
	const float dx = x1 - x0, dy = y1 - y0;
	const float dist = sqrtf(dx * dx + dy * dy);
	const int steps = std::max(1, (int)(dist / std::max(1.0f, rad * 0.35f)));
	for (int i = 0; i <= steps; i++) {
		const float t = (float)i / (float)steps;
		edDrawDisc(layer, w, h, x0 + dx * t, y0 + dy * t, rad, cr, cg, cb, ca, erase);
	}
}

static void edRasterMaskDisc(uint8_t* mask, int w, int h, float cx, float cy, float rad) {
	const int x0 = std::max(0, (int)floorf(cx - rad));
	const int x1 = std::min(w - 1, (int)ceilf(cx + rad));
	const int y0 = std::max(0, (int)floorf(cy - rad));
	const int y1 = std::min(h - 1, (int)ceilf(cy + rad));
	const float r2 = rad * rad;
	for (int y = y0; y <= y1; y++) {
		const float dy = y - cy;
		for (int x = x0; x <= x1; x++) {
			const float dx = x - cx;
			if (dx * dx + dy * dy <= r2) mask[(size_t)y * w + x] = 255;
		}
	}
}

static void edCompositeMarkup(photo_io::ImageRGBA16* img, const std::vector<MarkupStroke>& strokes) {
	if (!img || strokes.empty() || img->w <= 0 || img->h <= 0) return;
	const int w = img->w, h = img->h;
	std::vector<uint8_t> layer((size_t)w * (size_t)h * 4, 0);
	std::vector<uint8_t> hlMask;
	const float scale = (float)w / 1000.0f;
	for (const auto& st : strokes) {
		if (st.pts.empty()) continue;
		const u32 c = kMarkupColors[st.colorIdx & 3];
		const uint8_t cr = (uint8_t)(c & 255);
		const uint8_t cg = (uint8_t)((c >> 8) & 255);
		const uint8_t cb = (uint8_t)((c >> 16) & 255);
		const bool erase = (st.kind == MK_ERASER);
		const float rad = std::max(1.0f, st.size * (st.kind == MK_HIGHLIGHT ? 1.85f : 0.6f) * scale);
		if (st.kind == MK_HIGHLIGHT) {
			// True translucent highlighter: build a single coverage mask so overlapping stamps NEVER stack opaque!
			hlMask.assign((size_t)w * (size_t)h, 0);
			if (st.pts.size() == 1) {
				edRasterMaskDisc(hlMask.data(), w, h, st.pts[0].u * w, st.pts[0].v * h, rad);
			} else {
				for (size_t i = 1; i < st.pts.size(); i++) {
					const float x0 = st.pts[i - 1].u * w, y0 = st.pts[i - 1].v * h;
					const float x1 = st.pts[i].u * w, y1 = st.pts[i].v * h;
					const float dx = x1 - x0, dy = y1 - y0;
					const float dist = sqrtf(dx * dx + dy * dy);
					const int steps = std::max(1, (int)(dist / std::max(1.0f, rad * 0.25f)));
					for (int s = 0; s <= steps; s++) {
						const float t = (float)s / (float)steps;
						edRasterMaskDisc(hlMask.data(), w, h, x0 + dx * t, y0 + dy * t, rad);
					}
				}
			}
			const uint8_t ha = 92;  // ~36% translucent marker tint
			for (size_t i = 0; i < (size_t)w * (size_t)h; i++) {
				if (!hlMask[i]) continue;
				uint8_t* p = layer.data() + i * 4;
				const float sa = ha / 255.0f;
				const float da = p[3] / 255.0f;
				const float oa = sa + da * (1.0f - sa);
				if (oa > 0.001f) {
					p[0] = (uint8_t)((cr * sa + p[0] * da * (1.0f - sa)) / oa);
					p[1] = (uint8_t)((cg * sa + p[1] * da * (1.0f - sa)) / oa);
					p[2] = (uint8_t)((cb * sa + p[2] * da * (1.0f - sa)) / oa);
					p[3] = (uint8_t)(oa * 255.0f);
				}
			}
		} else if (st.kind == MK_PENCIL || st.kind == MK_ERASER) {
			if (st.pts.size() == 1) {
				edDrawDisc(layer.data(), w, h, st.pts[0].u * w, st.pts[0].v * h, rad, cr, cg, cb, 255, erase);
			} else {
				for (size_t i = 1; i < st.pts.size(); i++) {
					edDrawSeg(layer.data(), w, h, st.pts[i - 1].u * w, st.pts[i - 1].v * h, st.pts[i].u * w, st.pts[i].v * h, rad, cr, cg, cb, 255, erase);
				}
			}
		} else if (st.pts.size() >= 2) {
			const float x0 = st.pts.front().u * w, y0 = st.pts.front().v * h;
			const float x1 = st.pts.back().u * w, y1 = st.pts.back().v * h;
			if (st.kind == MK_LINE) {
				edDrawSeg(layer.data(), w, h, x0, y0, x1, y1, rad, cr, cg, cb, 255, false);
			} else if (st.kind == MK_ARROW) {
				edDrawSeg(layer.data(), w, h, x0, y0, x1, y1, rad, cr, cg, cb, 255, false);
				const float ang = atan2f(y1 - y0, x1 - x0);
				const float head = std::max(10.0f, rad * 4.5f);
				edDrawSeg(layer.data(), w, h, x1, y1, x1 - cosf(ang - 0.5f) * head, y1 - sinf(ang - 0.5f) * head, rad, cr, cg, cb, 255, false);
				edDrawSeg(layer.data(), w, h, x1, y1, x1 - cosf(ang + 0.5f) * head, y1 - sinf(ang + 0.5f) * head, rad, cr, cg, cb, 255, false);
			} else if (st.kind == MK_BOX) {
				edDrawSeg(layer.data(), w, h, x0, y0, x1, y0, rad, cr, cg, cb, 255, false);
				edDrawSeg(layer.data(), w, h, x1, y0, x1, y1, rad, cr, cg, cb, 255, false);
				edDrawSeg(layer.data(), w, h, x1, y1, x0, y1, rad, cr, cg, cb, 255, false);
				edDrawSeg(layer.data(), w, h, x0, y1, x0, y0, rad, cr, cg, cb, 255, false);
			}
		}
	}
	for (size_t i = 0; i < (size_t)w * (size_t)h; i++) {
		const uint8_t la = layer[i * 4 + 3];
		if (!la) continue;
		const float sa = la / 255.0f;
		uint16_t* dst = img->px.data() + i * 4;
		// Highlighter gently illuminates dark regions while preserving text/UI contrast underneath.
		const float rSrc = layer[i * 4 + 0] * 257.0f;
		const float gSrc = layer[i * 4 + 1] * 257.0f;
		const float bSrc = layer[i * 4 + 2] * 257.0f;
		if (la < 200) {
			const float mixR = fmaxf(dst[0] * (1.0f - sa) + rSrc * sa, dst[0] * 0.62f + rSrc * 0.38f * sa);
			const float mixG = fmaxf(dst[1] * (1.0f - sa) + gSrc * sa, dst[1] * 0.62f + gSrc * 0.38f * sa);
			const float mixB = fmaxf(dst[2] * (1.0f - sa) + bSrc * sa, dst[2] * 0.62f + bSrc * 0.38f * sa);
			dst[0] = (uint16_t)clampf(mixR, 0.0f, 65535.0f);
			dst[1] = (uint16_t)clampf(mixG, 0.0f, 65535.0f);
			dst[2] = (uint16_t)clampf(mixB, 0.0f, 65535.0f);
		} else {
			dst[0] = (uint16_t)(rSrc * sa + dst[0] * (1.0f - sa));
			dst[1] = (uint16_t)(gSrc * sa + dst[1] * (1.0f - sa));
			dst[2] = (uint16_t)(bSrc * sa + dst[2] * (1.0f - sa));
		}
	}
}

static void edCompositeStamp(photo_io::ImageRGBA16* img) {
	if (!img || img->w < 64 || img->h < 32) return;
	// Subtle corner watermark pill ("FRUIT SLICER") baked cleanly into pixels.
	const int bh = std::max(14, img->h / 24);
	const int bw = std::min(img->w - 8, bh * 6);
	const int x0 = img->w - bw - std::max(8, img->w / 60);
	const int y0 = img->h - bh - std::max(8, img->h / 60);
	for (int y = y0; y < y0 + bh; y++) {
		for (int x = x0; x < x0 + bw; x++) {
			uint16_t* p = img->px.data() + ((size_t)y * img->w + x) * 4;
			const bool border = (x == x0 || x == x0 + bw - 1 || y == y0 || y == y0 + bh - 1);
			if (border) {
				p[0] = (uint16_t)(65535 * 0.65f + p[0] * 0.35f);
				p[1] = (uint16_t)(54000 * 0.65f + p[1] * 0.35f);
				p[2] = (uint16_t)(28000 * 0.65f + p[2] * 0.35f);
			} else {
				p[0] = (uint16_t)(p[0] * 0.55f);
				p[1] = (uint16_t)(p[1] * 0.55f);
				p[2] = (uint16_t)(p[2] * 0.55f);
			}
		}
	}
}

static void edBakeFull(photo_io::ImageRGBA16* out, bool applyCrop) {
	photo_io::ImageRGBA16 geo;
	edTransformGeo(sEdSrcFull, sEdParams.rot90, sEdParams.flipH, sEdParams.flipV, &geo);
	if (applyCrop) edCropImage(geo, sEdParams.cx0, sEdParams.cy0, sEdParams.cx1, sEdParams.cy1, out);
	else *out = std::move(geo);
	edApplyColorGrading(out, sEdParams);
	edCompositeMarkup(out, sEdStrokes);
	if (sEdParams.stampOn && applyCrop) edCompositeStamp(out);
}

static void edRebuildPreview() {
	if (sEdSrcProxy.w <= 0 || sEdSrcProxy.h <= 0) return;
	photo_io::ImageRGBA16 geo;
	edTransformGeo(sEdSrcProxy, sEdParams.rot90, sEdParams.flipH, sEdParams.flipV, &geo);
	// In Crop tab show full image with darkened outer mask; elsewhere show cropped result.
	if (sEdTool == PT_CROP) sEdBakedProxy = std::move(geo);
	else edCropImage(geo, sEdParams.cx0, sEdParams.cy0, sEdParams.cx1, sEdParams.cy1, &sEdBakedProxy);
	edApplyColorGrading(&sEdBakedProxy, sEdParams);
	if (sEdTool != PT_CROP) {
		edCompositeMarkup(&sEdBakedProxy, sEdStrokes);
		if (sEdParams.stampOn) edCompositeStamp(&sEdBakedProxy);
	} else if (!sEdStrokes.empty()) {
		edCompositeMarkup(&sEdBakedProxy, sEdStrokes);
	}
	const int w = sEdBakedProxy.w, h = sEdBakedProxy.h;
	sEdPreviewRGBA.resize((size_t)w * (size_t)h * 4);
	memset(sEdHist, 0, sizeof sEdHist);
	sEdClipLow = sEdClipHigh = 0;
	for (size_t i = 0; i < (size_t)w * (size_t)h; i++) {
		const uint8_t r = (uint8_t)((sEdBakedProxy.px[i * 4 + 0] + 128) / 257);
		const uint8_t g = (uint8_t)((sEdBakedProxy.px[i * 4 + 1] + 128) / 257);
		const uint8_t b = (uint8_t)((sEdBakedProxy.px[i * 4 + 2] + 128) / 257);
		const uint8_t a = (uint8_t)((sEdBakedProxy.px[i * 4 + 3] + 128) / 257);
		sEdPreviewRGBA[i * 4 + 0] = r;
		sEdPreviewRGBA[i * 4 + 1] = g;
		sEdPreviewRGBA[i * 4 + 2] = b;
		sEdPreviewRGBA[i * 4 + 3] = a;
		sEdHist[0][r >> 2]++;
		sEdHist[1][g >> 2]++;
		sEdHist[2][b >> 2]++;
		if (r <= 2 && g <= 2 && b <= 2) sEdClipLow++;
		if (r >= 253 && g >= 253 && b >= 253) sEdClipHigh++;
	}
	if (!sEdPreviewTex || sEdPrevW != w || sEdPrevH != h) {
		photo_io::destroyPreviewTex(sEdPreviewTex);
		sEdPreviewTex = photo_io::createPreviewTex(w, h);
		sEdPrevW = w;
		sEdPrevH = h;
	}
	photo_io::updatePreviewTex(sEdPreviewTex, sEdPreviewRGBA.data(), w, h);
	sEdDirty = false;
}

static void edTargetExportSize(int* outW, int* outH) {
	int bw = sEdSrcFull.w, bh = sEdSrcFull.h;
	if (sEdParams.rot90 & 1) std::swap(bw, bh);
	const int cw = std::max(1, (int)std::lround(bw * (sEdParams.cx1 - sEdParams.cx0)));
	const int ch = std::max(1, (int)std::lround(bh * (sEdParams.cy1 - sEdParams.cy0)));
	const float aspect = (float)cw / (float)ch;
	if (sEdExpRes == 0) { *outW = cw; *outH = ch; return; }
	if (sEdExpRes == 5) { *outW = std::max(1, cw / 2); *outH = std::max(1, ch / 2); return; }
	const int maxW[4] = {3840, 2560, 1920, 1280};
	const int tw = std::min(cw, maxW[sEdExpRes - 1]);
	*outW = tw;
	*outH = std::max(1, (int)std::lround(tw / aspect));
}

static void openPhotoEditor(const char* path) {
	if (!path || !path[0]) return;
	if (!photo_io::loadImage(path, &sEdSrcFull)) {
		galToast("Could not open screenshot");
		return;
	}
	snprintf(sEdPath, sizeof sEdPath, "%s", path);
	const char* sl = strrchr(path, '/');
	const char* bs = strrchr(path, '\\');
	const char* base = bs && (!sl || bs > sl) ? bs + 1 : (sl ? sl + 1 : path);
	const char* dot = strrchr(base, '.');
	const size_t n = dot && dot > base ? (size_t)(dot - base) : strlen(base);
	const size_t cp = n < sizeof(sEdStem) - 1 ? n : sizeof(sEdStem) - 1;
	memcpy(sEdStem, base, cp);
	sEdStem[cp] = 0;

	const int maxProxy = 640;
	if (sEdSrcFull.w > maxProxy) {
		const float k = (float)maxProxy / (float)sEdSrcFull.w;
		sEdSrcProxy = photo_io::resizeBilinear(sEdSrcFull, maxProxy, std::max(1, (int)std::lround(sEdSrcFull.h * k)));
	} else {
		sEdSrcProxy = sEdSrcFull;
	}
	photo_io::destroyPreviewTex(sEdOrigTex);
	sEdOrigTex = photo_io::createPreviewTex(sEdSrcProxy.w, sEdSrcProxy.h);
	if (sEdOrigTex) {
		std::vector<uint8_t> o8((size_t)sEdSrcProxy.w * (size_t)sEdSrcProxy.h * 4);
		for (size_t i = 0; i < o8.size(); i++) o8[i] = (uint8_t)((sEdSrcProxy.px[i] + 128) / 257);
		photo_io::updatePreviewTex(sEdOrigTex, o8.data(), sEdSrcProxy.w, sEdSrcProxy.h);
	}
	sEdParams = {};
	sEdStrokes.clear();
	sEdUndo.clear();
	sEdRedo.clear();
	sEdTool = PT_CROP;
	sEdAspect = 0;
	sEdZoom = 1.0f;
	sEdPanX = sEdPanY = 0.0f;
	sEdSaveModal = false;
	sEdExportModal = false;
	sEdAwaitingDialog = false;
	sEdHdr16 = false;
	sEdExpFmt = photo_io::FMT_PNG;
	sEdExpRes = 0;
	sEdExpComp = 35;
	sEdDirty = true;
	sEdExpEstDirty = true;
	sEdColorScroll = 0.0f;
	sEdToastT = 0.0f;
	edRebuildPreview();
	goTo(SCREEN_PHOTO_EDITOR, 1);
}

static void edApplyAspectPreset(int preset) {
	sEdAspect = preset;
	if (preset == 0) return;
	const float ratios[4] = {16.0f / 9.0f, 4.0f / 3.0f, 1.0f, 9.0f / 16.0f};
	const float targetR = ratios[preset - 1];
	const int gw = (sEdParams.rot90 & 1) ? sEdSrcFull.h : sEdSrcFull.w;
	const int gh = (sEdParams.rot90 & 1) ? sEdSrcFull.w : sEdSrcFull.h;
	const float imgR = (float)gw / std::max(1.0f, (float)gh);
	edPushUndo();
	float nw = 1.0f, nh = 1.0f;
	if (targetR > imgR) nh = imgR / targetR;
	else nw = targetR / imgR;
	sEdParams.cx0 = (1.0f - nw) * 0.5f;
	sEdParams.cx1 = sEdParams.cx0 + nw;
	sEdParams.cy0 = (1.0f - nh) * 0.5f;
	sEdParams.cy1 = sEdParams.cy0 + nh;
	sEdDirty = true;
	sEdExpEstDirty = true;
}

static void edCanvasRect(float wx, float wy, float ww, float wh, float* cx, float* cy, float* cw, float* ch, float* sx, float* sy, float* sw, float* sh) {
	*cx = wx + 6;
	*cy = wy + 30;
	*cw = ww * 0.67f - 10;
	*ch = wh - 36;
	const int iw = sEdCompareHeld ? sEdSrcProxy.w : sEdPrevW;
	const int ih = sEdCompareHeld ? sEdSrcProxy.h : sEdPrevH;
	float bx, by, bw, bh;
	galFitRect(iw, ih, *cx + 8, *cy + 8, *cw - 16, *ch - 16, &bx, &by, &bw, &bh);
	*sw = bw * sEdZoom;
	*sh = bh * sEdZoom;
	*sx = bx + (bw - *sw) * 0.5f + sEdPanX;
	*sy = by + (bh - *sh) * 0.5f + sEdPanY;
}

enum EdIcon {
	EI_BACK, EI_CROP, EI_MARKUP, EI_FILTERS, EI_COLOR, EI_UNDO, EI_REDO,
	EI_ORIG, EI_FIT, EI_ZOOM, EI_STAMP, EI_HIST, EI_SAVE, EI_EXPORT,
	EI_HIGHLIGHT, EI_ERASER, EI_LINE, EI_ARROW, EI_BOX
};

static void edDrawIcon(int ic, float x, float y, float s, u32 col) {
	const float cx = x + s * 0.5f, cy = y + s * 0.5f;
	switch (ic) {
		case EI_BACK:
			gfx::tri(x + 1, cy, col, x + s * 0.55f, y + 1.5f, col, x + s * 0.55f, y + s - 1.5f, col);
			gfx::rect(x + s * 0.45f, cy - 1.2f, s * 0.45f, 2.4f, col);
			break;
		case EI_CROP:
			gfx::rect(x + 2, y + 0.5f, 1.8f, s * 0.72f, col);
			gfx::rect(x + 2, y + s * 0.72f, s * 0.72f, 1.8f, col);
			gfx::rect(x + 0.5f, y + 2.5f, s * 0.72f, 1.6f, col);
			gfx::rect(x + s * 0.72f, y + 2.5f, 1.6f, s * 0.72f, col);
			break;
		case EI_MARKUP:
			gfx::tri(x + 1.5f, y + s - 1.5f, col, x + 4.5f, y + s - 2.5f, col, x + s - 2.0f, y + 3.2f, col);
			gfx::tri(x + 1.5f, y + s - 1.5f, col, x + s - 2.0f, y + 3.2f, col, x + s - 4.0f, y + 1.4f, col);
			break;
		case EI_FILTERS:
			gfx::rect(x + 1.5f, y + 2, s - 3, 2.0f, col);
			gfx::rect(x + 2.8f, y + 5.2f, s - 5.6f, 2.0f, withAlpha(col, 0.85f));
			gfx::rect(x + 4.0f, y + 8.4f, s - 8.0f, 2.0f, withAlpha(col, 0.7f));
			break;
		case EI_COLOR:
			for (int r = 0; r < 3; r++) {
				const float yy = y + 2.2f + r * 3.4f;
				const float kx = x + (r == 0 ? s * 0.65f : (r == 1 ? s * 0.30f : s * 0.52f));
				gfx::rect(x + 1, yy, s - 2, 1.3f, withAlpha(col, 0.6f));
				gfx::rect(kx - 1.3f, yy - 1.2f, 2.6f, 3.6f, col);
			}
			break;
		case EI_UNDO:
			gfx::tri(x + 1, y + 4.5f, col, x + 5, y + 1.5f, col, x + 5, y + 7.5f, col);
			gfx::rect(x + 4.5f, y + 3.6f, s - 6, 1.8f, col);
			gfx::rect(x + s - 2.8f, y + 4.5f, 1.8f, 4.5f, col);
			gfx::rect(x + 4.5f, y + 8.0f, s - 5.5f, 1.6f, col);
			break;
		case EI_REDO:
			gfx::tri(x + s - 1, y + 4.5f, col, x + s - 5, y + 1.5f, col, x + s - 5, y + 7.5f, col);
			gfx::rect(x + 1.5f, y + 3.6f, s - 6, 1.8f, col);
			gfx::rect(x + 1.0f, y + 4.5f, 1.8f, 4.5f, col);
			gfx::rect(x + 1.0f, y + 8.0f, s - 5.5f, 1.6f, col);
			break;
		case EI_ORIG:
			gfx::rect(x + 1, y + 1.5f, s * 0.45f, s - 3, col);
			gfx::rect(x + s * 0.5f, y + 1.5f, s * 0.45f, 1.5f, col);
			gfx::rect(x + s * 0.5f, y + s - 3.0f, s * 0.45f, 1.5f, col);
			gfx::rect(x + s - 2.2f, y + 1.5f, 1.5f, s - 3, col);
			break;
		case EI_FIT:
			gfx::rect(x + 1, y + 1, 3.5f, 1.5f, col); gfx::rect(x + 1, y + 1, 1.5f, 3.5f, col);
			gfx::rect(x + s - 4.5f, y + 1, 3.5f, 1.5f, col); gfx::rect(x + s - 2.5f, y + 1, 1.5f, 3.5f, col);
			gfx::rect(x + 1, y + s - 2.5f, 3.5f, 1.5f, col); gfx::rect(x + 1, y + s - 4.5f, 1.5f, 3.5f, col);
			gfx::rect(x + s - 4.5f, y + s - 2.5f, 3.5f, 1.5f, col); gfx::rect(x + s - 2.5f, y + s - 4.5f, 1.5f, 3.5f, col);
			break;
		case EI_ZOOM:
			gfx::rect(x + 1.5f, y + 1.5f, 6.2f, 1.5f, col); gfx::rect(x + 1.5f, y + 6.2f, 6.2f, 1.5f, col);
			gfx::rect(x + 1.5f, y + 1.5f, 1.5f, 6.2f, col); gfx::rect(x + 6.2f, y + 1.5f, 1.5f, 6.2f, col);
			gfx::tri(x + 6.5f, y + 7.5f, col, x + 7.8f, y + 6.5f, col, x + s - 1, y + s - 1.5f, col);
			break;
		case EI_STAMP:
			gfx::tri(cx, y + 1, col, x + s - 1.5f, cy, col, x + 1.5f, cy, col);
			gfx::tri(cx, y + s - 1, col, x + s - 1.5f, cy, col, x + 1.5f, cy, col);
			break;
		case EI_HIST:
			gfx::rect(x + 1.2f, y + 5.5f, 2.2f, s - 6.5f, col);
			gfx::rect(x + 4.5f, y + 2.0f, 2.2f, s - 3.0f, col);
			gfx::rect(x + 7.8f, y + 4.0f, 2.2f, s - 5.0f, col);
			break;
		case EI_SAVE:
			gfx::rect(x + 1.5f, y + 1.5f, s - 3, s - 3, col);
			gfx::rect(x + 3.2f, y + 1.8f, s - 6.4f, 3.0f, rgba(22, 18, 16, 255));
			gfx::rect(x + 3.0f, y + s - 4.8f, s - 6.0f, 3.0f, rgba(22, 18, 16, 255));
			break;
		case EI_EXPORT:
			gfx::tri(cx, y + 1.0f, col, x + s * 0.25f, y + 5.2f, col, x + s * 0.75f, y + 5.2f, col);
			gfx::rect(cx - 1.1f, y + 4.5f, 2.2f, 4.0f, col);
			gfx::rect(x + 1.5f, y + s - 3.2f, s - 3.0f, 1.8f, col);
			break;
		case EI_HIGHLIGHT:
			gfx::rect(x + 1.5f, y + 3.0f, s - 3.0f, 4.2f, withAlpha(col, 0.55f));
			gfx::rect(x + 1.5f, y + 7.6f, s - 3.0f, 1.5f, col);
			break;
		case EI_ERASER:
			gfx::rect(x + 2, y + 3, s - 4, s - 5, col);
			gfx::rect(x + 2.8f, y + 5.5f, s - 5.6f, 2.4f, rgba(28, 22, 18, 255));
			break;
		case EI_LINE:
			gfx::tri(x + 1.5f, y + s - 2.0f, col, x + 2.8f, y + s - 1.0f, col, x + s - 1.5f, y + 2.0f, col);
			break;
		case EI_ARROW:
			gfx::tri(x + s - 1.5f, y + 1.8f, col, x + s - 6.5f, y + 2.2f, col, x + s - 2.2f, y + 6.8f, col);
			gfx::tri(x + 1.5f, y + s - 2.0f, col, x + 3.0f, y + s - 1.0f, col, x + s - 3.0f, y + 3.0f, col);
			break;
		case EI_BOX:
			gfx::rect(x + 1.5f, y + 1.5f, s - 3, 1.5f, col); gfx::rect(x + 1.5f, y + s - 3, s - 3, 1.5f, col);
			gfx::rect(x + 1.5f, y + 1.5f, 1.5f, s - 3, col); gfx::rect(x + s - 3, y + 1.5f, 1.5f, s - 3, col);
			break;
	}
}

static bool edCheckHover(float x, float y, float w, float h, const char* tip) {
	const bool hvr = sEdHoverX >= x && sEdHoverX <= x + w && sEdHoverY >= y && sEdHoverY <= y + h;
	if (hvr && tip) {
		sEdTooltip = tip;
		sEdTipX = x + w * 0.5f;
		sEdTipY = y + h + 4.0f;
	}
	return hvr;
}

static void edSmallBtn(float x, float y, float w, float h, const char* lbl, bool active, bool disabled = false, int icon = -1, const char* tip = nullptr) {
	const bool hvr = !sEdSaveModal && !sEdExportModal && edCheckHover(x, y, w, h, tip);
	const u32 bg = disabled ? rgba(32, 26, 24, 185) : (active ? rgba(196, 138, 34, 255) : (hvr ? rgba(78, 56, 38, 250) : rgba(48, 36, 28, 238)));
	const u32 fg = disabled ? rgba(125, 115, 105, 165) : (active ? WHITE : COL_CREAM);
	gfx::rect(x, y, w, h, bg);
	const u32 bd = disabled ? rgba(62, 52, 46, 150) : (active ? COL_ACCENT : (hvr ? withAlpha(COL_ACCENT, 0.72f) : rgba(92, 70, 52, 190)));
	gfx::rect(x, y, w, 1.0f, bd);
	gfx::rect(x, y + h - 1.0f, w, 1.0f, bd);
	gfx::rect(x, y, 1.0f, h, bd);
	gfx::rect(x + w - 1.0f, y, 1.0f, h, bd);
	if (icon >= 0) {
		const float isz = fminf(11.0f, h - 6.0f);
		if (lbl && lbl[0]) {
			edDrawIcon(icon, x + 4.0f, y + (h - isz) * 0.5f, isz, fg);
			fitText(lbl, x + 16.0f + (w - 18.0f) * 0.5f, y + h * 0.5f - 4.2f, 0.25f, w - 19.0f, fg, ALIGN_CENTER);
		} else {
			edDrawIcon(icon, x + (w - isz) * 0.5f, y + (h - isz) * 0.5f, isz, fg);
		}
	} else {
		fitText(lbl, x + w * 0.5f, y + h * 0.5f - 4.5f, 0.26f, w - 6, fg, ALIGN_CENTER);
	}
}

static void edClampPan(float sw, float sh) {
	const float maxX = sw * 0.65f;
	const float maxY = sh * 0.65f;
	sEdPanX = clampf(sEdPanX, -maxX, maxX);
	sEdPanY = clampf(sEdPanY, -maxY, maxY);
}

static void edZoomAt(float newZoom, float anchorX, float anchorY, float wx, float wy, float ww, float wh) {
	float cx, cy, cw, ch, sx, sy, sw, sh;
	edCanvasRect(wx, wy, ww, wh, &cx, &cy, &cw, &ch, &sx, &sy, &sw, &sh);
	const float clamped = clampf(newZoom, 0.5f, 6.0f);
	if (sw > 1.0f && sh > 1.0f) {
		const float relX = (anchorX - (sx + sw * 0.5f));
		const float relY = (anchorY - (sy + sh * 0.5f));
		const float ratio = clamped / fmaxf(0.1f, sEdZoom);
		sEdPanX += relX * (1.0f - ratio);
		sEdPanY += relY * (1.0f - ratio);
	}
	sEdZoom = clamped;
	if (sEdZoom <= 1.01f) {
		sEdPanX = sEdPanY = 0.0f;
	} else {
		edCanvasRect(wx, wy, ww, wh, &cx, &cy, &cw, &ch, &sx, &sy, &sw, &sh);
		edClampPan(sw, sh);
	}
}

static void drawPhotoEditorOverlay() {
	if (sScreen != SCREEN_PHOTO_EDITOR) return;
	if (sEdDirty) edRebuildPreview();
	sEdTooltip = nullptr;
	float wx, wy, ww, wh;
	gfx::beginCorner();
	gfx::windowArea(&wx, &wy, &ww, &wh);
	gfx::rect(wx, wy, ww, wh, rgba(14, 12, 14, 255));

	// Studio top toolbar with gold accent line & vector icon buttons
	gfx::rect(wx, wy, ww, 28, rgba(24, 19, 17, 255));
	gfx::rect(wx, wy + 27, ww, 1.5f, withAlpha(COL_ACCENT, 0.55f));
	float tx = wx + 4;
	edSmallBtn(tx, wy + 4, 22, 20, "", false, false, EI_BACK, "Back to Gallery (Esc)"); tx += 25;
	gfx::rect(tx, wy + 6, 1, 16, rgba(95, 76, 58, 120)); tx += 4;
	static const char* const toolNames[4] = {"Crop", "Mark", "Filter", "Color"};
	static const int toolIcons[4] = {EI_CROP, EI_MARKUP, EI_FILTERS, EI_COLOR};
	static const char* const toolTips[4] = {
		"Crop, Aspect Presets, Rotate & Flip",
		"Markup: Pencil, Highlighter, Eraser & Shapes",
		"11 Built-In Photo Filters",
		"12-Slider Color Correction"
	};
	for (int i = 0; i < 4; i++) {
		edSmallBtn(tx, wy + 4, 48, 20, toolNames[i], sEdTool == i, false, toolIcons[i], toolTips[i]);
		tx += 50;
	}
	gfx::rect(tx, wy + 6, 1, 16, rgba(95, 76, 58, 120)); tx += 4;
	edSmallBtn(tx, wy + 4, 22, 20, "", false, sEdUndo.empty(), EI_UNDO, "Undo (Ctrl+Z)"); tx += 24;
	edSmallBtn(tx, wy + 4, 22, 20, "", false, sEdRedo.empty(), EI_REDO, "Redo (Ctrl+Y)"); tx += 24;
	edSmallBtn(tx, wy + 4, 22, 20, "", sEdCompareHeld, false, EI_ORIG, "Hold: Compare Original (\\)"); tx += 25;
	edSmallBtn(tx, wy + 4, 22, 20, "", sEdZoom <= 1.01f, false, EI_FIT, "Zoom to Fit"); tx += 24;
	edSmallBtn(tx, wy + 4, 22, 20, "", fabsf(sEdZoom - 2.0f) < 0.05f, false, EI_ZOOM, "Zoom 200% (Middle-Click Drag to Pan)"); tx += 25;
	edSmallBtn(tx, wy + 4, 22, 20, "", sEdParams.stampOn, false, EI_STAMP, "Toggle Fruit Slicer Corner Stamp"); tx += 24;
	edSmallBtn(tx, wy + 4, 22, 20, "", sEdParams.showHist, false, EI_HIST, "Toggle RGB Histogram & Clipping");
	edSmallBtn(wx + ww - 108, wy + 4, 48, 20, "Save", false, false, EI_SAVE, "Save Copy or Overwrite Original");
	edSmallBtn(wx + ww - 56, wy + 4, 52, 20, "Export", true, false, EI_EXPORT, "Export (PNG / JPEG / WebP & 16-bit HDR)");

	// Main canvas with subtle framing
	float cx, cy, cw, ch, sx, sy, sw, sh;
	edCanvasRect(wx, wy, ww, wh, &cx, &cy, &cw, &ch, &sx, &sy, &sw, &sh);
	gfx::rect(cx, cy, cw, ch, rgba(9, 8, 10, 255));
	gfx::rect(cx, cy, cw, 1, rgba(64, 52, 44, 140));
	gfx::rect(cx + cw - 1, cy, 1, ch, rgba(64, 52, 44, 140));
	gfx::setClip(cx, cy, cw, ch);
	void* showTex = sEdCompareHeld ? sEdOrigTex : sEdPreviewTex;
	if (showTex) gfx::drawExternal(showTex, sx, sy, sw, sh);

	// Crop handles & rule of thirds
	if (sEdTool == PT_CROP && !sEdCompareHeld) {
		const float rx0 = sx + sEdParams.cx0 * sw, ry0 = sy + sEdParams.cy0 * sh;
		const float rx1 = sx + sEdParams.cx1 * sw, ry1 = sy + sEdParams.cy1 * sh;
		gfx::rect(sx, sy, sw, ry0 - sy, rgba(0, 0, 0, 145));
		gfx::rect(sx, ry1, sw, sy + sh - ry1, rgba(0, 0, 0, 145));
		gfx::rect(sx, ry0, rx0 - sx, ry1 - ry0, rgba(0, 0, 0, 145));
		gfx::rect(rx1, ry0, sx + sw - rx1, ry1 - ry0, rgba(0, 0, 0, 145));
		gfx::rect(rx0, ry0, rx1 - rx0, 1.5f, COL_ACCENT);
		gfx::rect(rx0, ry1 - 1.5f, rx1 - rx0, 1.5f, COL_ACCENT);
		gfx::rect(rx0, ry0, 1.5f, ry1 - ry0, COL_ACCENT);
		gfx::rect(rx1 - 1.5f, ry0, 1.5f, ry1 - ry0, COL_ACCENT);
		const float tw = (rx1 - rx0) / 3.0f, th = (ry1 - ry0) / 3.0f;
		for (int i = 1; i <= 2; i++) {
			gfx::rect(rx0 + tw * i, ry0, 1, ry1 - ry0, rgba(255, 255, 255, 95));
			gfx::rect(rx0, ry0 + th * i, rx1 - rx0, 1, rgba(255, 255, 255, 95));
		}
		const float hs = 7.0f;
		gfx::rect(rx0 - hs * 0.5f, ry0 - hs * 0.5f, hs, hs, COL_ACCENT);
		gfx::rect(rx1 - hs * 0.5f, ry0 - hs * 0.5f, hs, hs, COL_ACCENT);
		gfx::rect(rx0 - hs * 0.5f, ry1 - hs * 0.5f, hs, hs, COL_ACCENT);
		gfx::rect(rx1 - hs * 0.5f, ry1 - hs * 0.5f, hs, hs, COL_ACCENT);
	}
	gfx::clearClip();

	// Canvas bottom-left zoom pill & pan hint
	{
		const float zx = cx + 8, zy = cy + ch - 24;
		gfx::rect(zx, zy, 88, 18, rgba(20, 16, 15, 215));
		edSmallBtn(zx + 2, zy + 2, 18, 14, "-", false, false, -1, "Zoom Out (-)");
		char zLbl[16];
		snprintf(zLbl, sizeof zLbl, "%d%%", (int)std::lround(sEdZoom * 100.0f));
		gfx::text(zLbl, zx + 44, zy + 4, 0.24f, COL_CREAM, ALIGN_CENTER);
		edSmallBtn(zx + 68, zy + 2, 18, 14, "+", false, false, -1, "Zoom In (+)");
		if (sEdZoom > 1.05f) {
			gfx::text("Middle-click drag to pan", zx + 96, zy + 4.5f, 0.22f, withAlpha(COL_DIM, 0.85f), ALIGN_LEFT);
		}
	}

	// Optional Live Histogram & Clipping overlay
	if (sEdParams.showHist) {
		const float hx = cx + cw - 112, hy = cy + ch - 48, hw = 104, hh = 40;
		gfx::rect(hx, hy, hw, hh, rgba(12, 10, 12, 210));
		gfx::rect(hx, hy, hw, 1, withAlpha(COL_ACCENT, 0.45f));
		int maxBin = 1;
		for (int c = 0; c < 3; c++)
			for (int i = 0; i < 64; i++)
				if (sEdHist[c][i] > maxBin) maxBin = sEdHist[c][i];
		const u32 cols[3] = {rgba(255, 80, 80, 160), rgba(80, 255, 110, 160), rgba(80, 150, 255, 160)};
		for (int i = 0; i < 64; i++) {
			for (int c = 0; c < 3; c++) {
				const float bh = ((float)sEdHist[c][i] / (float)maxBin) * (hh - 10);
				gfx::rect(hx + 4 + i * 1.5f, hy + hh - 2 - bh, 1.5f, bh, cols[c]);
			}
		}
		if (sEdClipLow > 20) gfx::rect(hx + 2, hy + 2, 6, 6, rgba(70, 140, 255, 230));
		if (sEdClipHigh > 20) gfx::rect(hx + hw - 8, hy + 2, 6, 6, rgba(255, 70, 70, 230));
	}

	// Right inspector sidebar (studio themed)
	const float rx = wx + ww * 0.67f, ry = wy + 31, rw = ww * 0.33f - 4, rh = wh - 35;
	gfx::rect(rx, ry, rw, rh, rgba(24, 19, 17, 252));
	gfx::rect(rx, ry, 1.5f, rh, withAlpha(COL_ACCENT, 0.35f));
	if (sEdTool == PT_CROP) {
		gfx::text("CROP & TRANSFORM", rx + rw * 0.5f, ry + 8, 0.30f, COL_ACCENT, ALIGN_CENTER);
		static const char* const kAsp[5] = {"Free", "16:9", "4:3", "1:1", "9:16"};
		float bx = rx + 8, by = ry + 28, bw = (rw - 24) / 3.0f;
		for (int i = 0; i < 5; i++) {
			edSmallBtn(bx + (i % 3) * (bw + 4), by + (i / 3) * 24, bw, 20, kAsp[i], sEdAspect == i);
		}
		const float ty2 = by + 58;
		edSmallBtn(rx + 8, ty2, (rw - 20) * 0.5f, 22, "Rotate 90", false, false, -1, "Rotate clockwise 90 degrees");
		edSmallBtn(rx + 12 + (rw - 20) * 0.5f, ty2, (rw - 20) * 0.5f, 22, "Flip H", sEdParams.flipH, false, -1, "Mirror horizontally");
		edSmallBtn(rx + 8, ty2 + 26, (rw - 20) * 0.5f, 22, "Flip V", sEdParams.flipV, false, -1, "Mirror vertically");
		edSmallBtn(rx + 12 + (rw - 20) * 0.5f, ty2 + 26, (rw - 20) * 0.5f, 22, "Reset Crop", false, false, -1, "Restore full image frame");
		gfx::text("Drag handles to crop", rx + rw * 0.5f, ry + rh - 20, 0.24f, COL_DIM, ALIGN_CENTER);
	} else if (sEdTool == PT_MARKUP) {
		gfx::text("MARKUP LAYER", rx + rw * 0.5f, ry + 8, 0.30f, COL_ACCENT, ALIGN_CENTER);
		static const char* const kMk[6] = {"Pencil", "Highlight", "Eraser", "Line", "Arrow", "Box"};
		static const int kMkIc[6] = {EI_MARKUP, EI_HIGHLIGHT, EI_ERASER, EI_LINE, EI_ARROW, EI_BOX};
		static const char* const kMkTip[6] = {
			"Freehand opaque pencil (Shift = line)",
			"Translucent marker (keeps text readable!)",
			"Erase markup only (image stays safe)",
			"Draw straight line",
			"Draw callout arrow",
			"Draw rectangle callout"
		};
		const float bw = (rw - 20) * 0.5f;
		for (int i = 0; i < 6; i++) {
			edSmallBtn(rx + 8 + (i & 1) * (bw + 4), ry + 28 + (i >> 1) * 24, bw, 20, kMk[i], sEdMarkupKind == i, false, kMkIc[i], kMkTip[i]);
		}
		char colLbl[32];
		snprintf(colLbl, sizeof colLbl, "Color: %s", kMarkupColorsName[sEdColorIdx & 3]);
		gfx::text(colLbl, rx + 8, ry + 106, 0.26f, COL_CREAM, ALIGN_LEFT);
		for (int i = 0; i < 4; i++) {
			const float sx0 = rx + 8 + i * 28, sy0 = ry + 122;
			gfx::rect(sx0 - 2, sy0 - 2, 24, 22, sEdColorIdx == i ? COL_ACCENT : rgba(60, 50, 44, 180));
			gfx::rect(sx0, sy0, 20, 18, kMarkupColors[i]);
		}
		char szL[32];
		snprintf(szL, sizeof szL, "Brush Size: %d", (int)sEdBrushSize);
		gfx::text(szL, rx + 8, ry + 150, 0.26f, COL_CREAM, ALIGN_LEFT);
		gfx::rect(rx + 8, ry + 166, rw - 16, 7, rgba(12, 10, 12, 255));
		const float f = clampf((sEdBrushSize - 2.0f) / 28.0f, 0.0f, 1.0f);
		gfx::rect(rx + 8, ry + 166, (rw - 16) * f, 7, COL_ACCENT);
		edSmallBtn(rx + 8, ry + rh - 28, rw - 16, 22, "Clear Markup", false, sEdStrokes.empty(), EI_ERASER, "Remove all markup strokes");
	} else if (sEdTool == PT_FILTERS) {
		gfx::text("FILTERS", rx + rw * 0.5f, ry + 8, 0.30f, COL_ACCENT, ALIGN_CENTER);
		const float bw = (rw - 20) * 0.5f;
		for (int i = 0; i < 11; i++) {
			edSmallBtn(rx + 8 + (i & 1) * (bw + 4), ry + 28 + (i >> 1) * 24, bw, 20, kFilterNames[i], sEdParams.filterId == i);
		}
	} else {
		gfx::text("COLOR CORRECTION", rx + rw * 0.5f, ry + 8, 0.30f, COL_ACCENT, ALIGN_CENTER);
		const float listTop = ry + 26, listH = rh - 58;
		gfx::setClip(rx, listTop, rw, listH);
		for (int i = 0; i < 12; i++) {
			const float sy0 = listTop + 4 + i * 24 - sEdColorScroll;
			if (sy0 + 22 < listTop || sy0 > listTop + listH) continue;
			gfx::text(kSliderNames[i], rx + 8, sy0, 0.25f, COL_CREAM, ALIGN_LEFT);
			char val[16];
			snprintf(val, sizeof val, "%+d", (int)std::lround(sEdParams.sliders[i]));
			gfx::text(val, rx + rw - 8, sy0, 0.24f, COL_ACCENT, ALIGN_RIGHT);
			const float bx = rx + 8, by = sy0 + 11, bw = rw - 16;
			gfx::rect(bx, by, bw, 6, rgba(12, 10, 12, 255));
			const float t = clampf((sEdParams.sliders[i] + 100.0f) / 200.0f, 0.0f, 1.0f);
			gfx::rect(bx + bw * 0.5f - 0.5f, by - 1, 1, 8, rgba(255, 255, 255, 110));
			gfx::rect(bx + bw * t - 3, by - 2, 6, 10, COL_ACCENT);
		}
		gfx::clearClip();
		edSmallBtn(rx + 8, ry + rh - 26, rw - 16, 20, "Reset All", false, false, -1, "Double-click any slider to reset just it");
	}

	// Save modal
	if (sEdSaveModal) {
		gfx::rect(wx, wy, ww, wh, rgba(0, 0, 0, 170));
		const float pw = 246, ph = 102, px = wx + (ww - pw) * 0.5f, py = wy + (wh - ph) * 0.5f;
		gfx::sign(sprites_plank_idx, px, py, pw, ph, COL_PLANK);
		gfx::text("Save Edited Screenshot", px + pw * 0.5f, py + 12, 0.36f, COL_ACCENT, ALIGN_CENTER);
		edSmallBtn(px + 14, py + 40, pw - 28, 22, "Save as Copy (Safe)", true, false, EI_SAVE);
		edSmallBtn(px + 14, py + 66, (pw - 32) * 0.5f, 22, "Overwrite Original", false);
		edSmallBtn(px + 18 + (pw - 32) * 0.5f, py + 66, (pw - 32) * 0.5f, 22, "Cancel", false);
	}

	// Studio Export modal (Format cards + HDR switch + Resolution chips + Compression & Est Size)
	if (sEdExportModal) {
		if (sEdExpEstDirty) {
			int ow = 0, oh = 0;
			edTargetExportSize(&ow, &oh);
			photo_io::ExportOpts eo{photo_io::effectiveFormat((photo_io::ExportFormat)sEdExpFmt, sEdHdr16), sEdHdr16, ow, oh, sEdExpComp};
			sEdExpEstBytes = photo_io::estimateExportSize(sEdSrcProxy, eo);
			const double ratio = ((double)ow * (double)oh) / std::max(1.0, (double)sEdSrcProxy.w * (double)sEdSrcProxy.h);
			if (ow > sEdSrcProxy.w) sEdExpEstBytes = (size_t)std::llround((double)sEdExpEstBytes * ratio);
			sEdExpEstDirty = false;
		}
		gfx::rect(wx, wy, ww, wh, rgba(0, 0, 0, 180));
		const float pw = 320, ph = 216, px = wx + (ww - pw) * 0.5f, py = wy + (wh - ph) * 0.5f;
		gfx::sign(sprites_plank_idx, px, py, pw, ph, COL_PLANK);
		gfx::text("EXPORT SCREENSHOT", px + pw * 0.5f, py + 10, 0.36f, COL_ACCENT, ALIGN_CENTER);
		// 3 Format Cards
		static const char* const kFmtL[3] = {"PNG", "JPEG", "WEBP"};
		static const char* const kFmtS[3] = {"Lossless / HDR", "Compact 8-bit", "Modern 8-bit"};
		const float fw = (pw - 36) / 3.0f;
		for (int i = 0; i < 3; i++) {
			const bool dis = sEdHdr16 && i != photo_io::FMT_PNG;
			const bool act = photo_io::effectiveFormat((photo_io::ExportFormat)sEdExpFmt, sEdHdr16) == i;
			const float fx = px + 14 + i * (fw + 4), fy = py + 32;
			gfx::rect(fx, fy, fw, 36, dis ? rgba(30, 26, 24, 185) : (act ? rgba(190, 134, 34, 245) : rgba(42, 32, 26, 235)));
			const u32 bd = dis ? rgba(60, 52, 48, 150) : (act ? COL_ACCENT : rgba(96, 74, 56, 200));
			gfx::rect(fx, fy, fw, 1.5f, bd); gfx::rect(fx, fy + 34.5f, fw, 1.5f, bd);
			gfx::rect(fx, fy, 1.5f, 36, bd); gfx::rect(fx + fw - 1.5f, fy, 1.5f, 36, bd);
			gfx::text(kFmtL[i], fx + fw * 0.5f, fy + 6, 0.31f, dis ? rgba(125, 115, 108, 170) : WHITE, ALIGN_CENTER);
			fitText(dis ? "8-bit only" : kFmtS[i], fx + fw * 0.5f, fy + 21, 0.20f, fw - 6, dis ? rgba(145, 110, 95, 180) : COL_CREAM, ALIGN_CENTER);
		}
		// HDR 16-bit pill toggle
		edSmallBtn(px + 14, py + 74, pw - 28, 22, sEdHdr16 ? "HDR (16-bit): ON  -  Locks 16-bit PNG (cICP)" : "HDR (16-bit): OFF  -  Standard 8-bit SDR", sEdHdr16);
		// Resolution clickable chip row
		static const char* const kResL[6] = {"Orig", "4K", "1440p", "1080p", "720p", "50%"};
		int ow = 0, oh = 0;
		edTargetExportSize(&ow, &oh);
		char rHdr[48];
		snprintf(rHdr, sizeof rHdr, "RESOLUTION  (%dx%d)", ow, oh);
		gfx::text(rHdr, px + 14, py + 102, 0.23f, COL_CREAM, ALIGN_LEFT);
		const float cwChip = (pw - 38) / 6.0f;
		for (int i = 0; i < 6; i++) {
			edSmallBtn(px + 14 + i * (cwChip + 2), py + 114, cwChip, 19, kResL[i], sEdExpRes == i);
		}
		// Compression slider + prominent Estimated Size badge
		char szStr[32], cLbl[32];
		galFormatSize((unsigned long long)sEdExpEstBytes, szStr, sizeof szStr);
		snprintf(cLbl, sizeof cLbl, "COMPRESSION: %d%%", sEdExpComp);
		gfx::text(cLbl, px + 14, py + 140, 0.24f, COL_CREAM, ALIGN_LEFT);
		char estLbl[40];
		snprintf(estLbl, sizeof estLbl, "EST ~%s", szStr);
		gfx::rect(px + pw - 96, py + 138, 82, 15, rgba(16, 12, 10, 225));
		gfx::text(estLbl, px + pw - 55, py + 140.5f, 0.24f, COL_ACCENT, ALIGN_CENTER);
		gfx::rect(px + 14, py + 157, pw - 28, 8, rgba(14, 10, 10, 255));
		gfx::rect(px + 14, py + 157, (pw - 28) * (sEdExpComp / 100.0f), 8, COL_ACCENT);
		gfx::text("Low", px + 14, py + 167, 0.19f, COL_DIM, ALIGN_LEFT);
		gfx::text("Balanced", px + pw * 0.5f, py + 167, 0.19f, COL_DIM, ALIGN_CENTER);
		gfx::text("Max", px + pw - 14, py + 167, 0.19f, COL_DIM, ALIGN_RIGHT);
		// Footer buttons
		edSmallBtn(px + 14, py + 183, (pw - 32) * 0.55f, 23, "Export...", true, sEdAwaitingDialog, EI_EXPORT);
		edSmallBtn(px + 18 + (pw - 32) * 0.55f, py + 183, (pw - 32) * 0.45f, 23, "Cancel", false);
	}

	// Hover tooltip pill
	if (sEdTooltip && !sEdSaveModal && !sEdExportModal) {
		const float tw = gfx::textWidth(sEdTooltip, 0.24f) + 12.0f;
		const float tx0 = clampf(sEdTipX - tw * 0.5f, wx + 4, wx + ww - tw - 4);
		const float ty0 = clampf(sEdTipY, wy + 2, wy + wh - 20);
		gfx::rect(tx0, ty0, tw, 15, rgba(14, 11, 10, 244));
		gfx::rect(tx0, ty0, tw, 1, withAlpha(COL_ACCENT, 0.7f));
		gfx::rect(tx0, ty0 + 14, tw, 1, withAlpha(COL_ACCENT, 0.7f));
		gfx::text(sEdTooltip, tx0 + tw * 0.5f, ty0 + 3, 0.24f, COL_ACCENT, ALIGN_CENTER);
	}

	if (sEdToastT > 0.0f && sEdToast[0]) {
		const float tw = gfx::textWidth(sEdToast, 0.30f) + 16.0f;
		const float tx0 = wx + (ww - tw) * 0.5f, ty0 = wy + wh - 28;
		gfx::rect(tx0, ty0, tw, 18, rgba(20, 14, 10, 230));
		gfx::text(sEdToast, wx + ww * 0.5f, ty0 + 4, 0.30f, COL_ACCENT, ALIGN_CENTER);
	}
}

static void edSaveCopyOrOverwrite(bool overwrite) {
	photo_io::ImageRGBA16 baked;
	edBakeFull(&baked, true);
	char outPath[512];
	if (overwrite) {
		snprintf(outPath, sizeof outPath, "%s", sEdPath);
	} else {
		const char* dir = gallery::screenshotsDir();
		snprintf(outPath, sizeof outPath, "%s/%s_edited.png", dir, sEdStem);
	}
	photo_io::ExportOpts eo{photo_io::FMT_PNG, false, baked.w, baked.h, 35};
	if (photo_io::saveImage(outPath, baked, eo)) {
		edToast(overwrite ? "Overwrote original" : "Saved copy!");
		if (overwrite) snprintf(sEdPath, sizeof sEdPath, "%s", outPath);
	} else {
		edToast("Save failed");
	}
	sEdSaveModal = false;
}

static void updatePhotoEditor(const Input& in, bool wasTouching) {
	if (sEdToastT > 0.0f) sEdToastT = fmaxf(0.0f, sEdToastT - kDt);
	sEdHoverX = (float)in.tx;
	sEdHoverY = (float)in.ty;
	const bool tap = in.touching && !wasTouching;
	const bool release = !in.touching && wasTouching;
	sEdCompareHeld = (in.editorCmd & 4) != 0;

	// Poll native OS save dialog
	if (sEdAwaitingDialog) {
		char picked[600] = {};
		bool cancelled = false;
		if (photo_io::pollSaveDialog(picked, sizeof picked, &cancelled)) {
			sEdAwaitingDialog = false;
			if (!cancelled && picked[0]) {
				photo_io::ImageRGBA16 baked;
				edBakeFull(&baked, true);
				int ow = 0, oh = 0;
				edTargetExportSize(&ow, &oh);
				const photo_io::ExportFormat ef = photo_io::effectiveFormat((photo_io::ExportFormat)sEdExpFmt, sEdHdr16);
				photo_io::ExportOpts eo{ef, sEdHdr16, ow, oh, sEdExpComp};
				if (photo_io::saveImage(picked, baked, eo)) edToast("Exported!");
				else edToast("Export failed");
				sEdExportModal = false;
			}
		}
		return;
	}

	float wx, wy, ww, wh;
	gfx::windowArea(&wx, &wy, &ww, &wh);

	if (in.editorCmd & 1) edDoUndo();
	if (in.editorCmd & 2) edDoRedo();
	if (in.editorCmd & 8) edZoomAt(sEdZoom * 1.2f, (float)in.tx, (float)in.ty, wx, wy, ww, wh);
	if (in.editorCmd & 16) edZoomAt(sEdZoom / 1.2f, (float)in.tx, (float)in.ty, wx, wy, ww, wh);

	// Modals
	if (sEdSaveModal) {
		if ((in.down & KEY_B) || (in.editorCmd & 32)) { sEdSaveModal = false; return; }
		if (tap) {
			const float pw = 246, ph = 102, px = wx + (ww - pw) * 0.5f, py = wy + (wh - ph) * 0.5f;
			if (in.tx >= px + 14 && in.tx <= px + pw - 14 && in.ty >= py + 40 && in.ty <= py + 62) edSaveCopyOrOverwrite(false);
			else if (in.ty >= py + 66 && in.ty <= py + 88) {
				if (in.tx >= px + 14 && in.tx <= px + 14 + (pw - 32) * 0.5f) edSaveCopyOrOverwrite(true);
				else if (in.tx >= px + 18 + (pw - 32) * 0.5f && in.tx <= px + pw - 14) sEdSaveModal = false;
			}
		}
		return;
	}
	if (sEdExportModal) {
		if ((in.down & KEY_B) || (in.editorCmd & 32)) { sEdExportModal = false; return; }
		const float pw = 320, ph = 216, px = wx + (ww - pw) * 0.5f, py = wy + (wh - ph) * 0.5f;
		if (tap) {
			if (in.ty >= py + 32 && in.ty <= py + 68) {
				const float fw = (pw - 36) / 3.0f;
				for (int i = 0; i < 3; i++) {
					if (in.tx >= px + 14 + i * (fw + 4) && in.tx <= px + 14 + i * (fw + 4) + fw) {
						if (!sEdHdr16 || i == photo_io::FMT_PNG) {
							sEdExpFmt = i;
							sEdExpEstDirty = true;
							audio::click(0.45f);
						}
					}
				}
			} else if (in.tx >= px + 14 && in.tx <= px + pw - 14 && in.ty >= py + 74 && in.ty <= py + 96) {
				sEdHdr16 = !sEdHdr16;
				if (sEdHdr16) sEdExpFmt = photo_io::FMT_PNG;
				sEdExpEstDirty = true;
				audio::click(0.45f);
			} else if (in.ty >= py + 114 && in.ty <= py + 133) {
				const float cwChip = (pw - 38) / 6.0f;
				for (int i = 0; i < 6; i++) {
					if (in.tx >= px + 14 + i * (cwChip + 2) && in.tx <= px + 14 + i * (cwChip + 2) + cwChip) {
						sEdExpRes = i;
						sEdExpEstDirty = true;
						audio::click(0.45f);
						break;
					}
				}
			} else if (in.ty >= py + 183 && in.ty <= py + 206) {
				if (in.tx >= px + 14 && in.tx <= px + 14 + (pw - 32) * 0.55f) {
					const photo_io::ExportFormat ef = photo_io::effectiveFormat((photo_io::ExportFormat)sEdExpFmt, sEdHdr16);
					char defName[160];
					snprintf(defName, sizeof defName, "%s_export%s", sEdStem, photo_io::formatExt(ef));
					sEdAwaitingDialog = true;
					photo_io::showSaveDialog(defName, ef);
				} else if (in.tx >= px + 18 + (pw - 32) * 0.55f && in.tx <= px + pw - 14) {
					sEdExportModal = false;
				}
			}
		}
		if (in.touching && in.tx >= px + 10 && in.tx <= px + pw - 10 && in.ty >= py + 150 && in.ty <= py + 170) {
			const int nc = (int)std::lround(clampf((in.tx - (px + 14)) / (pw - 28), 0.0f, 1.0f) * 100.0f);
			if (nc != sEdExpComp) { sEdExpComp = nc; sEdExpEstDirty = true; }
		}
		return;
	}

	if ((in.down & KEY_B) || (in.editorCmd & 32)) {
		audio::click(0.5f);
		galRescan(sEdPath);
		goTo(SCREEN_GALLERY, -1);
		return;
	}

	// Toolbar click handling
	if (tap && in.ty >= wy && in.ty <= wy + 28) {
		float tx = wx + 4;
		if (in.tx >= tx && in.tx <= tx + 22) { galRescan(sEdPath); goTo(SCREEN_GALLERY, -1); return; }
		tx += 30;
		for (int i = 0; i < 4; i++) {
			if (in.tx >= tx && in.tx <= tx + 48) {
				sEdTool = i;
				sEdDirty = true;
				audio::click(0.45f);
				return;
			}
			tx += 50;
		}
		tx += 5;
		if (in.tx >= tx && in.tx <= tx + 22) { edDoUndo(); return; } tx += 24;
		if (in.tx >= tx && in.tx <= tx + 22) { edDoRedo(); return; } tx += 24;
		if (in.tx >= tx && in.tx <= tx + 22) { sEdCompareHeld = true; return; } tx += 25;
		if (in.tx >= tx && in.tx <= tx + 22) { sEdZoom = 1.0f; sEdPanX = sEdPanY = 0.0f; return; } tx += 24;
		if (in.tx >= tx && in.tx <= tx + 22) { edZoomAt(2.0f, wx + ww * 0.33f, wy + wh * 0.5f, wx, wy, ww, wh); return; } tx += 25;
		if (in.tx >= tx && in.tx <= tx + 22) { edPushUndo(); sEdParams.stampOn = !sEdParams.stampOn; sEdDirty = true; return; } tx += 24;
		if (in.tx >= tx && in.tx <= tx + 22) { sEdParams.showHist = !sEdParams.showHist; return; }
		if (in.tx >= wx + ww - 108 && in.tx <= wx + ww - 60) { sEdSaveModal = true; return; }
		if (in.tx >= wx + ww - 56 && in.tx <= wx + ww - 4) { sEdExportModal = true; sEdExpEstDirty = true; return; }
	}

	float cx, cy, cw, ch, sx, sy, sw, sh;
	edCanvasRect(wx, wy, ww, wh, &cx, &cy, &cw, &ch, &sx, &sy, &sw, &sh);

	// Canvas zoom pill clicks
	if (tap && in.tx >= cx + 8 && in.tx <= cx + 96 && in.ty >= cy + ch - 24 && in.ty <= cy + ch - 6) {
		if (in.tx <= cx + 28) edZoomAt(sEdZoom / 1.25f, cx + cw * 0.5f, cy + ch * 0.5f, wx, wy, ww, wh);
		else if (in.tx >= cx + 76) edZoomAt(sEdZoom * 1.25f, cx + cw * 0.5f, cy + ch * 0.5f, wx, wy, ww, wh);
		return;
	}

	// Cursor-centered zoom & smooth clamped middle-click / Space+drag pan
	if (in.wheel != 0) {
		if (in.tx >= cx && in.tx <= cx + cw) {
			edZoomAt(sEdZoom * (in.wheel > 0 ? 1.18f : 0.85f), (float)in.tx, (float)in.ty, wx, wy, ww, wh);
		} else if (sEdTool == PT_COLOR) {
			sEdColorScroll = clampf(sEdColorScroll - in.wheel * 22.0f, 0.0f, fmaxf(0.0f, 12 * 24.0f - (wh - 92)));
		}
	}
	if ((in.middleHeld || (in.spaceHeld && in.touching)) && !sEdPanning) {
		sEdPanning = true;
		sEdPanStartX = (float)in.tx;
		sEdPanStartY = (float)in.ty;
		sEdPanOrigX = sEdPanX;
		sEdPanOrigY = sEdPanY;
	}
	if (sEdPanning) {
		if (!in.middleHeld && !(in.spaceHeld && in.touching)) sEdPanning = false;
		else {
			sEdPanX = sEdPanOrigX + (in.tx - sEdPanStartX);
			sEdPanY = sEdPanOrigY + (in.ty - sEdPanStartY);
			edClampPan(sw, sh);
		}
		return;
	}

	// Canvas interactions (Crop / Markup)
	const bool inCanvas = in.tx >= cx && in.tx <= cx + cw && in.ty >= cy && in.ty <= cy + ch;
	const float u = clampf((in.tx - sx) / fmaxf(1.0f, sw), 0.0f, 1.0f);
	const float v = clampf((in.ty - sy) / fmaxf(1.0f, sh), 0.0f, 1.0f);

	if (sEdTool == PT_CROP && inCanvas) {
		if (tap) {
			const float rx0 = sx + sEdParams.cx0 * sw, ry0 = sy + sEdParams.cy0 * sh;
			const float rx1 = sx + sEdParams.cx1 * sw, ry1 = sy + sEdParams.cy1 * sh;
			const float tol = 12.0f;
			if (fabsf(in.tx - rx0) < tol && fabsf(in.ty - ry0) < tol) sEdCropDrag = 0;
			else if (fabsf(in.tx - rx1) < tol && fabsf(in.ty - ry0) < tol) sEdCropDrag = 1;
			else if (fabsf(in.tx - rx0) < tol && fabsf(in.ty - ry1) < tol) sEdCropDrag = 2;
			else if (fabsf(in.tx - rx1) < tol && fabsf(in.ty - ry1) < tol) sEdCropDrag = 3;
			else if (in.tx >= rx0 && in.tx <= rx1 && in.ty >= ry0 && in.ty <= ry1) sEdCropDrag = 4;
			if (sEdCropDrag >= 0) {
				sEdDragStartU = u; sEdDragStartV = v;
				sEdDragOrigParams = sEdParams;
				sEdWaitingCropSnap = true;
			}
		}
	}
	if (sEdCropDrag >= 0) {
		if (in.touching) {
			if (sEdWaitingCropSnap) { edPushUndo(); sEdWaitingCropSnap = false; }
			const float minC = 0.08f;
			if (sEdCropDrag == 0) { sEdParams.cx0 = clampf(u, 0, sEdParams.cx1 - minC); sEdParams.cy0 = clampf(v, 0, sEdParams.cy1 - minC); }
			else if (sEdCropDrag == 1) { sEdParams.cx1 = clampf(u, sEdParams.cx0 + minC, 1); sEdParams.cy0 = clampf(v, 0, sEdParams.cy1 - minC); }
			else if (sEdCropDrag == 2) { sEdParams.cx0 = clampf(u, 0, sEdParams.cx1 - minC); sEdParams.cy1 = clampf(v, sEdParams.cy0 + minC, 1); }
			else if (sEdCropDrag == 3) { sEdParams.cx1 = clampf(u, sEdParams.cx0 + minC, 1); sEdParams.cy1 = clampf(v, sEdParams.cy0 + minC, 1); }
			else if (sEdCropDrag == 4) {
				const float dx = u - sEdDragStartU, dy = v - sEdDragStartV;
				const float cwN = sEdDragOrigParams.cx1 - sEdDragOrigParams.cx0;
				const float chN = sEdDragOrigParams.cy1 - sEdDragOrigParams.cy0;
				sEdParams.cx0 = clampf(sEdDragOrigParams.cx0 + dx, 0, 1 - cwN);
				sEdParams.cy0 = clampf(sEdDragOrigParams.cy0 + dy, 0, 1 - chN);
				sEdParams.cx1 = sEdParams.cx0 + cwN;
				sEdParams.cy1 = sEdParams.cy0 + chN;
			}
			sEdExpEstDirty = true;
		} else {
			sEdCropDrag = -1;
		}
		return;
	}

	if (sEdTool == PT_MARKUP && inCanvas) {
		if (tap) {
			edPushUndo();
			MarkupStroke st;
			st.kind = (sEdMarkupKind == MK_PENCIL && in.shiftHeld) ? MK_LINE : sEdMarkupKind;
			st.colorIdx = sEdColorIdx;
			st.size = sEdBrushSize;
			st.pts.push_back({u, v});
			sEdStrokes.push_back(st);
			sEdDrawingStroke = true;
			sEdDirty = true;
		}
	}
	if (sEdDrawingStroke) {
		if (in.touching && !sEdStrokes.empty()) {
			auto& st = sEdStrokes.back();
			if (st.kind == MK_PENCIL || st.kind == MK_HIGHLIGHT || st.kind == MK_ERASER) {
				const auto& lp = st.pts.back();
				if (fabsf(lp.u - u) + fabsf(lp.v - v) > 0.002f) {
					st.pts.push_back({u, v});
					sEdDirty = true;
				}
			} else {
				if (st.pts.size() == 1) st.pts.push_back({u, v});
				else st.pts.back() = {u, v};
				sEdDirty = true;
			}
		} else {
			sEdDrawingStroke = false;
			sEdExpEstDirty = true;
		}
		return;
	}

	// Sidebar interactions
	const float rx = wx + ww * 0.67f, ry = wy + 30, rw = ww * 0.33f - 4, rh = wh - 34;
	if (sEdTool == PT_CROP && tap && in.tx >= rx) {
		const float bw = (rw - 24) / 3.0f;
		for (int i = 0; i < 5; i++) {
			const float bx = rx + 8 + (i % 3) * (bw + 4), by = ry + 28 + (i / 3) * 24;
			if (in.tx >= bx && in.tx <= bx + bw && in.ty >= by && in.ty <= by + 20) { edApplyAspectPreset(i); return; }
		}
		const float ty2 = ry + 86, hw = (rw - 20) * 0.5f;
		if (in.ty >= ty2 && in.ty <= ty2 + 22) {
			if (in.tx < rx + 10 + hw) { edPushUndo(); sEdParams.rot90 = (sEdParams.rot90 + 1) & 3; sEdDirty = true; }
			else { edPushUndo(); sEdParams.flipH = !sEdParams.flipH; sEdDirty = true; }
			sEdExpEstDirty = true;
		} else if (in.ty >= ty2 + 26 && in.ty <= ty2 + 48) {
			if (in.tx < rx + 10 + hw) { edPushUndo(); sEdParams.flipV = !sEdParams.flipV; sEdDirty = true; }
			else { edPushUndo(); sEdParams.cx0 = 0; sEdParams.cy0 = 0; sEdParams.cx1 = 1; sEdParams.cy1 = 1; sEdAspect = 0; sEdDirty = true; }
			sEdExpEstDirty = true;
		}
	} else if (sEdTool == PT_MARKUP && in.tx >= rx) {
		if (tap) {
			const float bw = (rw - 20) * 0.5f;
			for (int i = 0; i < 6; i++) {
				const float bx = rx + 8 + (i & 1) * (bw + 4), by = ry + 28 + (i >> 1) * 24;
				if (in.tx >= bx && in.tx <= bx + bw && in.ty >= by && in.ty <= by + 20) { sEdMarkupKind = i; return; }
			}
			for (int i = 0; i < 4; i++) {
				if (in.tx >= rx + 8 + i * 28 && in.tx <= rx + 28 + i * 28 && in.ty >= ry + 122 && in.ty <= ry + 140) { sEdColorIdx = i; return; }
			}
			if (in.ty >= ry + rh - 28 && in.ty <= ry + rh - 6 && !sEdStrokes.empty()) {
				edPushUndo(); sEdStrokes.clear(); sEdDirty = true; sEdExpEstDirty = true; return;
			}
		}
		if (in.touching && in.ty >= ry + 160 && in.ty <= ry + 178) {
			sEdBrushSize = 2.0f + clampf((in.tx - (rx + 8)) / (rw - 16), 0.0f, 1.0f) * 28.0f;
		}
	} else if (sEdTool == PT_FILTERS && tap && in.tx >= rx) {
		const float bw = (rw - 20) * 0.5f;
		for (int i = 0; i < 11; i++) {
			const float bx = rx + 8 + (i & 1) * (bw + 4), by = ry + 28 + (i >> 1) * 24;
			if (in.tx >= bx && in.tx <= bx + bw && in.ty >= by && in.ty <= by + 20) {
				edPushUndo();
				sEdParams.filterId = i;
				sEdDirty = true;
				sEdExpEstDirty = true;
				audio::click(0.45f);
				return;
			}
		}
	} else if (sEdTool == PT_COLOR) {
		const float listTop = ry + 26, listH = rh - 58;
		if (tap && in.tx >= rx && in.ty >= ry + rh - 26 && in.ty <= ry + rh - 6) { edResetAll(); return; }
		if (tap && in.tx >= rx && in.ty >= listTop && in.ty <= listTop + listH) {
			const int idx = (int)((in.ty - (listTop + 4) + sEdColorScroll) / 24.0f);
			if (idx >= 0 && idx < 12) {
				if (idx == sEdLastSliderIdx && (sTime - sEdLastSliderClickT) < 0.35f) {
					edPushUndo();
					sEdParams.sliders[idx] = 0.0f;
					sEdDirty = true;
					sEdExpEstDirty = true;
					sEdLastSliderIdx = -1;
					return;
				}
				sEdLastSliderIdx = idx;
				sEdLastSliderClickT = sTime;
				sEdActiveSlider = idx;
				sEdWaitingSliderSnap = true;
			}
		}
		if (sEdActiveSlider >= 0 && in.touching) {
			if (sEdWaitingSliderSnap) { edPushUndo(); sEdWaitingSliderSnap = false; }
			const float v01 = clampf((in.tx - (rx + 8)) / (rw - 16), 0.0f, 1.0f);
			sEdParams.sliders[sEdActiveSlider] = v01 * 200.0f - 100.0f;
			sEdDirty = true;
			sEdExpEstDirty = true;
		}
		if (release) sEdActiveSlider = -1;
	}
}
#endif
