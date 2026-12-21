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

// ---- Light Studio Palette (3 neutrals + 1 Cobalt accent) ----
static inline u32 edCanvasBg() { return rgba(232, 236, 241, 255); }
static inline u32 edSurface() { return rgba(255, 255, 255, 255); }
static inline u32 edCardBg() { return rgba(247, 249, 252, 255); }
static inline u32 edSegTrack() { return rgba(238, 242, 246, 255); }
static inline u32 edHoverBg() { return rgba(241, 245, 249, 255); }
static inline u32 edBorder() { return rgba(223, 228, 236, 255); }
static inline u32 edCardBorder() { return rgba(230, 235, 242, 255); }
static inline u32 edBorderStrong() { return rgba(203, 213, 225, 255); }
static inline u32 edInk() { return rgba(24, 32, 44, 255); }
static inline u32 edMuted() { return rgba(96, 110, 130, 255); }
static inline u32 edDisabledInk() { return rgba(168, 178, 194, 255); }
static inline u32 edAccent() { return rgba(37, 99, 235, 255); }
static inline u32 edAccentHover() { return rgba(29, 78, 216, 255); }
static inline u32 edAccentSoft() { return rgba(239, 244, 255, 255); }
static inline u32 edAccentRing() { return rgba(191, 219, 254, 255); }
static inline u32 edTrackOff() { return rgba(226, 232, 240, 255); }
static inline u32 edDividerSoft() { return rgba(237, 241, 247, 255); }

// ---- Smooth Rounded Geometry & Outline-Free Typography Helpers ----
static void edFillCircle(float cx, float cy, float r, u32 col) {
	if (r <= 0.1f) return;
	constexpr int kSeg = 16;
	constexpr float kStep = 6.283185307f / kSeg;
	for (int i = 0; i < kSeg; i++) {
		const float a0 = i * kStep, a1 = (i + 1) * kStep;
		gfx::tri(cx, cy, col,
		         cx + cosf(a0) * r, cy + sinf(a0) * r, col,
		         cx + cosf(a1) * r, cy + sinf(a1) * r, col);
	}
}

static void edCornerFan(float cx, float cy, float r, float startAngle, u32 col) {
	constexpr int kSeg = 6;
	constexpr float kStep = 1.570796327f / kSeg;
	for (int i = 0; i < kSeg; i++) {
		const float a0 = startAngle + i * kStep, a1 = startAngle + (i + 1) * kStep;
		gfx::tri(cx, cy, col,
		         cx + cosf(a0) * r, cy + sinf(a0) * r, col,
		         cx + cosf(a1) * r, cy + sinf(a1) * r, col);
	}
}

static void edRoundRect(float x, float y, float w, float h, float r, u32 col) {
	if (w <= 0.0f || h <= 0.0f) return;
	const float mr = fminf(w, h) * 0.5f;
	r = clampf(r, 0.0f, mr);
	if (r <= 0.25f) {
		gfx::rect(x, y, w, h, col);
		return;
	}
	gfx::rect(x + r, y, w - r * 2.0f, h, col);
	gfx::rect(x, y + r, r, h - r * 2.0f, col);
	gfx::rect(x + w - r, y + r, r, h - r * 2.0f, col);
	edCornerFan(x + w - r, y + h - r, r, 0.0f, col);
	edCornerFan(x + r, y + h - r, r, 1.570796327f, col);
	edCornerFan(x + r, y + r, r, 3.141592654f, col);
	edCornerFan(x + w - r, y + r, r, 4.712388980f, col);
}

static void edCornerArc(float cx, float cy, float rIn, float rOut, float startAngle, u32 col) {
	constexpr int kSeg = 6;
	constexpr float kStep = 1.570796327f / kSeg;
	for (int i = 0; i < kSeg; i++) {
		const float a0 = startAngle + i * kStep, a1 = startAngle + (i + 1) * kStep;
		const float c0 = cosf(a0), s0 = sinf(a0);
		const float c1 = cosf(a1), s1 = sinf(a1);
		const float ix0 = cx + c0 * rIn, iy0 = cy + s0 * rIn;
		const float ox0 = cx + c0 * rOut, oy0 = cy + s0 * rOut;
		const float ix1 = cx + c1 * rIn, iy1 = cy + s1 * rIn;
		const float ox1 = cx + c1 * rOut, oy1 = cy + s1 * rOut;
		gfx::tri(ix0, iy0, col, ox0, oy0, col, ox1, oy1, col);
		gfx::tri(ix0, iy0, col, ox1, oy1, col, ix1, iy1, col);
	}
}

static void edRoundBorder(float x, float y, float w, float h, float r, float t, u32 col) {
	if (w <= 0.0f || h <= 0.0f || t <= 0.0f) return;
	const float mr = fminf(w, h) * 0.5f;
	r = clampf(r, 0.0f, mr);
	const float rIn = fmaxf(0.0f, r - t);
	if (r <= 0.25f) {
		gfx::rect(x, y, w, t, col);
		gfx::rect(x, y + h - t, w, t, col);
		gfx::rect(x, y + t, t, h - t * 2.0f, col);
		gfx::rect(x + w - t, y + t, t, h - t * 2.0f, col);
		return;
	}
	gfx::rect(x + r, y, w - r * 2.0f, t, col);
	gfx::rect(x + r, y + h - t, w - r * 2.0f, t, col);
	gfx::rect(x, y + r, t, h - r * 2.0f, col);
	gfx::rect(x + w - t, y + r, t, h - r * 2.0f, col);
	edCornerArc(x + w - r, y + h - r, rIn, r, 0.0f, col);
	edCornerArc(x + r, y + h - r, rIn, r, 1.570796327f, col);
	edCornerArc(x + r, y + r, rIn, r, 3.141592654f, col);
	edCornerArc(x + w - r, y + r, rIn, r, 4.712388980f, col);
}

static void edSoftShadow(float x, float y, float w, float h, float r, float spread, float maxAlpha) {
	const int a0 = (int)(maxAlpha * 0.26f);
	const int a1 = (int)(maxAlpha * 0.42f);
	const int a2 = (int)(maxAlpha * 0.65f);
	edRoundRect(x - spread, y - spread * 0.25f + spread * 0.55f, w + spread * 2.0f, h + spread * 1.4f, r + spread * 0.8f, rgba(15, 23, 42, a0));
	edRoundRect(x - spread * 0.55f, y + spread * 0.30f, w + spread * 1.1f, h + spread * 0.7f, r + spread * 0.45f, rgba(15, 23, 42, a1));
	edRoundRect(x - 0.5f, y + spread * 0.20f, w + 1.0f, h + spread * 0.25f, r + 0.5f, rgba(15, 23, 42, a2));
}

static void edFitPlain(const char* s, float x, float y, float scale, float maxW, u32 col, Align align) {
	if (!s || !s[0]) return;
	const float w = gfx::textWidth(s, scale);
	float sc = scale;
	if (w > maxW && maxW > 4.0f) sc = scale * (maxW / w);
	const float dy = (scale - sc) * 14.0f;
	gfx::textPlain(s, x, y + dy, sc, col, align);
}

// Compute crisp vertically centered y offset for gfx::textPlain inside a box of height h.
static inline float edTextMidY(float y, float h, float scale) {
	return y + h * 0.5f - scale * 15.5f;
}

static void edSliderTrack(float x, float y, float w, float h, float t01, bool bipolar) {
	t01 = clampf(t01, 0.0f, 1.0f);
	const float r = h * 0.5f;
	edRoundRect(x, y, w, h, r, edTrackOff());
	if (bipolar) {
		const float mid = x + w * 0.5f;
		const float px = x + w * t01;
		const float fx = fminf(mid, px);
		const float fw = fabsf(px - mid);
		if (fw > 1.0f) edRoundRect(fx, y, fw, h, r, edAccent());
		gfx::rect(mid - 0.5f, y - 1.5f, 1.0f, h + 3.0f, edBorderStrong());
	} else {
		const float fw = w * t01;
		if (fw > 1.0f) edRoundRect(x, y, fw, h, r, edAccent());
	}
	const float kx = x + w * t01;
	const float ky = y + h * 0.5f;
	const float kr = 4.8f;
	const bool adjusted = bipolar ? fabsf(t01 - 0.5f) > 0.005f : t01 > 0.01f;
	edFillCircle(kx, ky + 0.9f, kr + 0.6f, rgba(15, 23, 42, 34));
	edFillCircle(kx, ky, kr, edSurface());
	edRoundBorder(kx - kr, ky - kr, kr * 2.0f, kr * 2.0f, kr, 1.25f, adjusted ? edAccent() : edBorderStrong());
}

// ---- Shared Layout Struct (single source of truth for drawing and hit-testing) ----
struct EdLayout {
	float wx, wy, ww, wh;
	float topH;
	float canvasX, canvasY, canvasW, canvasH;
	float sideX, sideY, sideW, sideH;
	float pad;
	float innerX, innerW;

	// Toolbar controls
	float backX, backW;
	float segX, segY, segW, segH, segBtnW;
	float utilX, utilStep, utilW;
	float saveX, saveW;
	float exportX, exportW;

	// Zoom pill
	float zoomX, zoomY, zoomW, zoomH;

	// Modals
	float saveMx, saveMy, saveMw, saveMh;
	float expMx, expMy, expMw, expMh;
};

static EdLayout edComputeLayout(float wx, float wy, float ww, float wh) {
	EdLayout L{};
	L.wx = wx; L.wy = wy; L.ww = ww; L.wh = wh;
	L.topH = 34.0f;
	const float sideFrac = clampf(0.32f, 0.28f, 0.35f);
	L.sideW = clampf(ww * sideFrac, 155.0f, 240.0f);
	L.canvasW = ww - L.sideW;
	L.canvasX = wx;
	L.canvasY = wy + L.topH;
	L.canvasH = wh - L.topH;
	L.sideX = wx + L.canvasW;
	L.sideY = wy + L.topH;
	L.sideH = wh - L.topH;
	L.pad = 12.0f;
	L.innerX = L.sideX + L.pad;
	L.innerW = L.sideW - L.pad * 2.0f;

	// Toolbar adaptive packing
	L.backX = wx + 8.0f;
	L.backW = 24.0f;
	L.exportW = 58.0f;
	L.saveW = 48.0f;
	L.exportX = wx + ww - 8.0f - L.exportW;
	L.saveX = L.exportX - 6.0f - L.saveW;

	const float availMid = L.saveX - 8.0f - (L.backX + L.backW + 8.0f);
	L.utilW = 21.0f;
	L.utilStep = 23.0f;
	const float utilClusterW = 7.0f * L.utilStep + 6.0f;  // 7 icons + tiny divider gap
	const float segDesiredW = 204.0f;
	L.segW = clampf(fminf(segDesiredW, availMid - utilClusterW - 14.0f), 144.0f, 212.0f);
	L.segH = 24.0f;
	L.segY = wy + (L.topH - L.segH) * 0.5f;
	L.segBtnW = (L.segW - 4.0f) * 0.25f;

	// Place segmented control left of utility cluster, centered-ish inside mid area
	const float midGroupW = L.segW + 12.0f + utilClusterW;
	const float midStart = (L.backX + L.backW + 10.0f) + fmaxf(0.0f, (availMid - midGroupW) * 0.35f);
	L.segX = midStart;
	L.utilX = L.segX + L.segW + 12.0f;

	// Floating bottom-left zoom pill
	L.zoomW = 86.0f;
	L.zoomH = 20.0f;
	L.zoomX = L.canvasX + 12.0f;
	L.zoomY = L.canvasY + L.canvasH - 30.0f;

	// Modals
	L.saveMw = 264.0f;
	L.saveMh = 124.0f;
	L.saveMx = wx + (ww - L.saveMw) * 0.5f;
	L.saveMy = wy + (wh - L.saveMh) * 0.5f;

	L.expMw = 340.0f;
	L.expMh = 244.0f;
	L.expMx = wx + (ww - L.expMw) * 0.5f;
	L.expMy = wy + (wh - L.expMh) * 0.5f;
	return L;
}

static float edUtilBtnX(const EdLayout& L, int idx) {
	// Small visual gap between Undo/Redo (0,1), Compare/Fit/200% (2,3,4), Stamp/Hist (5,6)
	float x = L.utilX + idx * L.utilStep;
	if (idx >= 2) x += 4.0f;
	if (idx >= 5) x += 4.0f;
	return x;
}

static void edCanvasRect(float wx, float wy, float ww, float wh, float* cx, float* cy, float* cw, float* ch, float* sx, float* sy, float* sw, float* sh) {
	const EdLayout L = edComputeLayout(wx, wy, ww, wh);
	*cx = L.canvasX;
	*cy = L.canvasY;
	*cw = L.canvasW;
	*ch = L.canvasH;
	const int iw = sEdCompareHeld ? sEdSrcProxy.w : sEdPrevW;
	const int ih = sEdCompareHeld ? sEdSrcProxy.h : sEdPrevH;
	float bx, by, bw, bh;
	galFitRect(iw, ih, *cx + 16.0f, *cy + 16.0f, *cw - 32.0f, *ch - 48.0f, &bx, &by, &bw, &bh);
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
			gfx::tri(x + 1.0f, cy, col, x + s * 0.52f, y + 1.8f, col, x + s * 0.52f, y + s - 1.8f, col);
			gfx::rect(x + s * 0.44f, cy - 1.0f, s * 0.44f, 2.0f, col);
			break;
		case EI_CROP:
			gfx::rect(x + 2.2f, y + 0.6f, 1.4f, s * 0.72f, col);
			gfx::rect(x + 2.2f, y + s * 0.72f, s * 0.72f, 1.4f, col);
			gfx::rect(x + 0.6f, y + 2.4f, s * 0.72f, 1.4f, col);
			gfx::rect(x + s * 0.72f, y + 2.4f, 1.4f, s * 0.72f, col);
			break;
		case EI_MARKUP:
			gfx::tri(x + 1.4f, y + s - 1.4f, col, x + 4.4f, y + s - 2.3f, col, x + s - 1.9f, y + 3.2f, col);
			gfx::tri(x + 1.4f, y + s - 1.4f, col, x + s - 1.9f, y + 3.2f, col, x + s - 3.9f, y + 1.4f, col);
			break;
		case EI_FILTERS:
			gfx::rect(x + 1.4f, y + 2.0f, s - 2.8f, 1.6f, col);
			gfx::rect(x + 2.7f, y + 5.0f, s - 5.4f, 1.6f, withAlpha(col, 0.78f));
			gfx::rect(x + 4.0f, y + 8.0f, s - 8.0f, 1.6f, withAlpha(col, 0.56f));
			break;
		case EI_COLOR:
			for (int r = 0; r < 3; r++) {
				const float yy = y + 2.1f + r * 3.3f;
				const float kx = x + (r == 0 ? s * 0.66f : (r == 1 ? s * 0.32f : s * 0.54f));
				gfx::rect(x + 1.0f, yy, s - 2.0f, 1.2f, withAlpha(col, 0.55f));
				edFillCircle(kx, yy + 0.6f, 1.55f, col);
			}
			break;
		case EI_UNDO:
			gfx::tri(x + 0.9f, y + 4.2f, col, x + 4.6f, y + 1.4f, col, x + 4.6f, y + 7.0f, col);
			gfx::rect(x + 4.2f, y + 3.5f, s - 5.6f, 1.5f, col);
			gfx::rect(x + s - 2.8f, y + 4.2f, 1.5f, 4.4f, col);
			gfx::rect(x + 4.2f, y + 7.5f, s - 5.6f, 1.5f, col);
			break;
		case EI_REDO:
			gfx::tri(x + s - 0.9f, y + 4.2f, col, x + s - 4.6f, y + 1.4f, col, x + s - 4.6f, y + 7.0f, col);
			gfx::rect(x + 1.4f, y + 3.5f, s - 5.6f, 1.5f, col);
			gfx::rect(x + 1.3f, y + 4.2f, 1.5f, 4.4f, col);
			gfx::rect(x + 1.4f, y + 7.5f, s - 5.6f, 1.5f, col);
			break;
		case EI_ORIG:
			gfx::rect(x + 1.2f, y + 1.5f, s * 0.42f, s - 3.0f, col);
			gfx::rect(x + s * 0.5f, y + 1.5f, s * 0.42f, 1.4f, col);
			gfx::rect(x + s * 0.5f, y + s - 2.9f, s * 0.42f, 1.4f, col);
			gfx::rect(x + s - 2.4f, y + 1.5f, 1.4f, s - 3.0f, col);
			break;
		case EI_FIT:
			gfx::rect(x + 1.0f, y + 1.0f, 3.2f, 1.4f, col); gfx::rect(x + 1.0f, y + 1.0f, 1.4f, 3.2f, col);
			gfx::rect(x + s - 4.2f, y + 1.0f, 3.2f, 1.4f, col); gfx::rect(x + s - 2.4f, y + 1.0f, 1.4f, 3.2f, col);
			gfx::rect(x + 1.0f, y + s - 2.4f, 3.2f, 1.4f, col); gfx::rect(x + 1.0f, y + s - 4.2f, 1.4f, 3.2f, col);
			gfx::rect(x + s - 4.2f, y + s - 2.4f, 3.2f, 1.4f, col); gfx::rect(x + s - 2.4f, y + s - 4.2f, 1.4f, 3.2f, col);
			break;
		case EI_ZOOM:
			edRoundBorder(x + 1.2f, y + 1.2f, s * 0.62f, s * 0.62f, s * 0.31f, 1.3f, col);
			gfx::tri(x + s * 0.58f, y + s * 0.69f, col, x + s * 0.69f, y + s * 0.58f, col, x + s - 1.0f, y + s - 1.3f, col);
			break;
		case EI_STAMP:
			gfx::tri(cx, y + 1.0f, col, x + s - 1.4f, cy, col, x + 1.4f, cy, col);
			gfx::tri(cx, y + s - 1.0f, col, x + s - 1.4f, cy, col, x + 1.4f, cy, col);
			break;
		case EI_HIST:
			gfx::rect(x + 1.2f, y + 5.2f, 2.0f, s - 6.2f, col);
			gfx::rect(x + 4.4f, y + 2.0f, 2.0f, s - 3.0f, col);
			gfx::rect(x + 7.6f, y + 3.8f, 2.0f, s - 4.8f, col);
			break;
		case EI_SAVE:
			// Clean open-stroke save floppy outline (no hardcoded background cutouts)
			edRoundBorder(x + 1.3f, y + 1.3f, s - 2.6f, s - 2.6f, 1.4f, 1.25f, col);
			gfx::rect(x + 3.2f, y + 1.6f, s - 6.4f, 2.6f, withAlpha(col, 0.35f));
			edRoundBorder(x + 3.0f, y + s - 4.8f, s - 6.0f, 3.4f, 0.6f, 1.1f, col);
			break;
		case EI_EXPORT:
			gfx::tri(cx, y + 0.9f, col, x + s * 0.24f, y + 4.8f, col, x + s * 0.76f, y + 4.8f, col);
			gfx::rect(cx - 0.9f, y + 4.2f, 1.8f, 3.8f, col);
			gfx::rect(x + 1.4f, y + s - 2.9f, s - 2.8f, 1.5f, col);
			break;
		case EI_HIGHLIGHT:
			gfx::rect(x + 1.4f, y + 2.8f, s - 2.8f, 4.0f, withAlpha(col, 0.42f));
			gfx::rect(x + 1.4f, y + 7.4f, s - 2.8f, 1.4f, col);
			break;
		case EI_ERASER:
			// Clean two-tone tilted eraser block (works on any surface color)
			edRoundBorder(x + 1.6f, y + 2.6f, s - 3.2f, s - 4.8f, 1.2f, 1.2f, col);
			gfx::rect(x + 2.6f, y + 3.6f, (s - 5.2f) * 0.5f, s - 6.8f, withAlpha(col, 0.38f));
			gfx::rect(x + cx - 0.5f, y + 3.6f, 1.0f, s - 6.8f, col);
			break;
		case EI_LINE:
			gfx::tri(x + 1.4f, y + s - 2.0f, col, x + 2.7f, y + s - 0.9f, col, x + s - 1.4f, y + 1.9f, col);
			break;
		case EI_ARROW:
			gfx::tri(x + s - 1.4f, y + 1.7f, col, x + s - 6.2f, y + 2.1f, col, x + s - 2.1f, y + 6.5f, col);
			gfx::tri(x + 1.4f, y + s - 2.0f, col, x + 2.9f, y + s - 0.9f, col, x + s - 2.8f, y + 2.8f, col);
			break;
		case EI_BOX:
			edRoundBorder(x + 1.4f, y + 1.4f, s - 2.8f, s - 2.8f, 1.2f, 1.3f, col);
			break;
	}
}

static bool edCheckHover(float x, float y, float w, float h, const char* tip) {
	const bool hvr = sEdHoverX >= x && sEdHoverX <= x + w && sEdHoverY >= y && sEdHoverY <= y + h;
	if (hvr && tip) {
		sEdTooltip = tip;
		sEdTipX = x + w * 0.5f;
		sEdTipY = y + h + 5.0f;
	}
	return hvr;
}

enum EdBtnStyle {
	EBS_SECONDARY = 0,  // White rounded surface + hairline border
	EBS_PRIMARY = 1,    // Solid Cobalt Blue rounded button + white text
	EBS_GHOST = 2,      // Transparent until hovered
	EBS_SEGMENT = 3     // Elevated white rounded pill inside segmented track
};

static void edBtn(float x, float y, float w, float h, const char* lbl, bool active, bool disabled = false, int icon = -1, const char* tip = nullptr, int style = EBS_SECONDARY, float r = 5.0f) {
	const bool hvr = !sEdSaveModal && !sEdExportModal && edCheckHover(x, y, w, h, tip);
	u32 bg = rgba(0, 0, 0, 0);
	u32 bd = rgba(0, 0, 0, 0);
	u32 fg = edInk();
	u32 icCol = edMuted();

	if (style == EBS_PRIMARY) {
		bg = disabled ? edTrackOff() : (hvr ? edAccentHover() : edAccent());
		fg = disabled ? edDisabledInk() : WHITE;
		icCol = fg;
	} else if (style == EBS_GHOST) {
		bg = disabled ? rgba(0, 0, 0, 0) : (active ? edAccentSoft() : (hvr ? edHoverBg() : rgba(0, 0, 0, 0)));
		bd = (!disabled && active) ? edAccentRing() : rgba(0, 0, 0, 0);
		fg = disabled ? edDisabledInk() : (active ? edAccent() : edInk());
		icCol = fg;
	} else if (style == EBS_SEGMENT) {
		if (active) {
			edSoftShadow(x, y, w, h, r, 2.0f, 24.0f);
			bg = edSurface();
			bd = edCardBorder();
			fg = edInk();
			icCol = edAccent();
		} else {
			bg = hvr ? rgba(255, 255, 255, 130) : rgba(0, 0, 0, 0);
			fg = hvr ? edInk() : edMuted();
			icCol = fg;
		}
	} else {
		bg = disabled ? edCardBg() : (active ? edAccentSoft() : (hvr ? edHoverBg() : edSurface()));
		bd = disabled ? edCardBorder() : (active ? edAccent() : (hvr ? edBorderStrong() : edBorder()));
		fg = disabled ? edDisabledInk() : (active ? edAccent() : edInk());
		icCol = fg;
	}

	if ((bg >> 24) > 0) edRoundRect(x, y, w, h, r, bg);
	if ((bd >> 24) > 0) edRoundBorder(x, y, w, h, r, 1.0f, bd);

	if (icon >= 0) {
		const float isz = fminf(10.5f, h - 7.0f);
		if (lbl && lbl[0]) {
			const float maxTw = w - isz - 12.0f;
			const float sc = 0.25f;
			const float tw = fminf(maxTw, gfx::textWidth(lbl, sc));
			const float totalW = isz + 4.0f + tw;
			const float sx = x + (w - totalW) * 0.5f;
			edDrawIcon(icon, sx, y + (h - isz) * 0.5f, isz, icCol);
			edFitPlain(lbl, sx + isz + 4.0f, edTextMidY(y, h, sc), sc, maxTw, fg, ALIGN_LEFT);
		} else {
			edDrawIcon(icon, x + (w - isz) * 0.5f, y + (h - isz) * 0.5f, isz, icCol);
		}
	} else if (lbl && lbl[0]) {
		const float sc = 0.25f;
		edFitPlain(lbl, x + w * 0.5f, edTextMidY(y, h, sc), sc, w - 10.0f, fg, ALIGN_CENTER);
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
	const EdLayout L = edComputeLayout(wx, wy, ww, wh);

	// Light studio canvas backdrop
	gfx::rect(wx, wy, ww, wh, edCanvasBg());

	// Crisp white top bar with hairline separator
	gfx::rect(wx, wy, ww, L.topH, edSurface());
	gfx::rect(wx, wy + L.topH - 1.0f, ww, 1.0f, edBorder());

	// Back button
	edBtn(L.backX, wy + 6.0f, L.backW, 22.0f, "", false, false, EI_BACK, "Back to Gallery (Esc)", EBS_GHOST, 5.0f);

	// Centered segmented tool switcher
	edRoundRect(L.segX, L.segY, L.segW, L.segH, 6.5f, edSegTrack());
	static const char* const toolNames[4] = {"Crop", "Mark", "Filter", "Color"};
	static const int toolIcons[4] = {EI_CROP, EI_MARKUP, EI_FILTERS, EI_COLOR};
	static const char* const toolTips[4] = {
		"Crop, Aspect Presets, Rotate & Flip",
		"Markup: Pencil, Highlighter, Eraser & Shapes",
		"11 Built-In Photo Filters",
		"12-Slider Color Correction"
	};
	for (int i = 0; i < 4; i++) {
		edBtn(L.segX + 2.0f + i * L.segBtnW, L.segY + 2.0f, L.segBtnW, L.segH - 4.0f,
		      toolNames[i], sEdTool == i, false, toolIcons[i], toolTips[i], EBS_SEGMENT, 5.0f);
	}

	// Utility ghost icon cluster
	const float uY = wy + 6.5f;
	edBtn(edUtilBtnX(L, 0), uY, L.utilW, 21.0f, "", false, sEdUndo.empty(), EI_UNDO, "Undo (Ctrl+Z)", EBS_GHOST, 4.5f);
	edBtn(edUtilBtnX(L, 1), uY, L.utilW, 21.0f, "", false, sEdRedo.empty(), EI_REDO, "Redo (Ctrl+Y)", EBS_GHOST, 4.5f);
	gfx::rect(edUtilBtnX(L, 1) + L.utilW + 2.5f, wy + 10.0f, 1.0f, 14.0f, edBorder());
	edBtn(edUtilBtnX(L, 2), uY, L.utilW, 21.0f, "", sEdCompareHeld, false, EI_ORIG, "Hold: Compare Original (\\)", EBS_GHOST, 4.5f);
	edBtn(edUtilBtnX(L, 3), uY, L.utilW, 21.0f, "", sEdZoom <= 1.01f, false, EI_FIT, "Zoom to Fit", EBS_GHOST, 4.5f);
	edBtn(edUtilBtnX(L, 4), uY, L.utilW, 21.0f, "", fabsf(sEdZoom - 2.0f) < 0.05f, false, EI_ZOOM, "Zoom 200% (Middle-Click Drag to Pan)", EBS_GHOST, 4.5f);
	gfx::rect(edUtilBtnX(L, 4) + L.utilW + 2.5f, wy + 10.0f, 1.0f, 14.0f, edBorder());
	edBtn(edUtilBtnX(L, 5), uY, L.utilW, 21.0f, "", sEdParams.stampOn, false, EI_STAMP, "Toggle Corner Watermark", EBS_GHOST, 4.5f);
	edBtn(edUtilBtnX(L, 6), uY, L.utilW, 21.0f, "", sEdParams.showHist, false, EI_HIST, "Toggle RGB Histogram", EBS_GHOST, 4.5f);

	// Right action buttons: secondary Save + primary Cobalt Export
	edBtn(L.saveX, wy + 6.0f, L.saveW, 22.0f, "Save", false, false, EI_SAVE, "Save Copy or Overwrite", EBS_SECONDARY, 5.5f);
	edBtn(L.exportX, wy + 6.0f, L.exportW, 22.0f, "Export", true, false, EI_EXPORT, "Export PNG / JPEG / WebP / HDR", EBS_PRIMARY, 5.5f);

	// Canvas workspace with soft drop-shadow framed photo
	float cx, cy, cw, ch, sx, sy, sw, sh;
	edCanvasRect(wx, wy, ww, wh, &cx, &cy, &cw, &ch, &sx, &sy, &sw, &sh);
	gfx::setClip(cx, cy, cw, ch);
	void* showTex = sEdCompareHeld ? sEdOrigTex : sEdPreviewTex;
	if (showTex) {
		edSoftShadow(sx, sy, sw, sh, 2.0f, 5.0f, 44.0f);
		gfx::rect(sx - 1.0f, sy - 1.0f, sw + 2.0f, sh + 2.0f, edSurface());
		gfx::drawExternal(showTex, sx, sy, sw, sh);
	}

	// Clean Crop overlay & circular handles
	if (sEdTool == PT_CROP && !sEdCompareHeld) {
		const float rx0 = sx + sEdParams.cx0 * sw, ry0 = sy + sEdParams.cy0 * sh;
		const float rx1 = sx + sEdParams.cx1 * sw, ry1 = sy + sEdParams.cy1 * sh;
		gfx::rect(sx, sy, sw, ry0 - sy, rgba(15, 23, 42, 125));
		gfx::rect(sx, ry1, sw, sy + sh - ry1, rgba(15, 23, 42, 125));
		gfx::rect(sx, ry0, rx0 - sx, ry1 - ry0, rgba(15, 23, 42, 125));
		gfx::rect(rx1, ry0, sx + sw - rx1, ry1 - ry0, rgba(15, 23, 42, 125));
		const float tw = (rx1 - rx0) / 3.0f, th = (ry1 - ry0) / 3.0f;
		for (int i = 1; i <= 2; i++) {
			gfx::rect(rx0 + tw * i, ry0, 1.0f, ry1 - ry0, rgba(255, 255, 255, 110));
			gfx::rect(rx0, ry0 + th * i, rx1 - rx0, 1.0f, rgba(255, 255, 255, 110));
		}
		gfx::rect(rx0, ry0, rx1 - rx0, 1.5f, edSurface());
		gfx::rect(rx0, ry1 - 1.5f, rx1 - rx0, 1.5f, edSurface());
		gfx::rect(rx0, ry0, 1.5f, ry1 - ry0, edSurface());
		gfx::rect(rx1 - 1.5f, ry0, 1.5f, ry1 - ry0, edSurface());
		const float hx[4] = {rx0, rx1, rx0, rx1};
		const float hy[4] = {ry0, ry0, ry1, ry1};
		for (int i = 0; i < 4; i++) {
			edFillCircle(hx[i], hy[i] + 0.8f, 5.2f, rgba(15, 23, 42, 55));
			edFillCircle(hx[i], hy[i], 4.6f, edSurface());
			edRoundBorder(hx[i] - 4.6f, hy[i] - 4.6f, 9.2f, 9.2f, 4.6f, 1.5f, edAccent());
		}
	}
	gfx::clearClip();

	// Floating bottom-left zoom pill
	edSoftShadow(L.zoomX, L.zoomY, L.zoomW, L.zoomH, 10.0f, 3.0f, 28.0f);
	edRoundRect(L.zoomX, L.zoomY, L.zoomW, L.zoomH, 10.0f, edSurface());
	edRoundBorder(L.zoomX, L.zoomY, L.zoomW, L.zoomH, 10.0f, 1.0f, edBorder());
	edBtn(L.zoomX + 3.0f, L.zoomY + 2.0f, 18.0f, 16.0f, "-", false, false, -1, "Zoom Out (-)", EBS_GHOST, 8.0f);
	char zLbl[16];
	snprintf(zLbl, sizeof zLbl, "%d%%", (int)std::lround(sEdZoom * 100.0f));
	gfx::textPlain(zLbl, L.zoomX + L.zoomW * 0.5f, edTextMidY(L.zoomY, L.zoomH, 0.23f), 0.23f, edInk(), ALIGN_CENTER);
	edBtn(L.zoomX + L.zoomW - 21.0f, L.zoomY + 2.0f, 18.0f, 16.0f, "+", false, false, -1, "Zoom In (+)", EBS_GHOST, 8.0f);
	if (sEdZoom > 1.05f) {
		const float phx = L.zoomX + L.zoomW + 8.0f;
		const char* hint = "Middle-click drag to pan";
		const float phw = gfx::textWidth(hint, 0.21f) + 14.0f;
		edRoundRect(phx, L.zoomY + 1.0f, phw, L.zoomH - 2.0f, 9.0f, rgba(255, 255, 255, 220));
		edRoundBorder(phx, L.zoomY + 1.0f, phw, L.zoomH - 2.0f, 9.0f, 1.0f, edCardBorder());
		gfx::textPlain(hint, phx + phw * 0.5f, edTextMidY(L.zoomY + 1.0f, L.zoomH - 2.0f, 0.21f), 0.21f, edMuted(), ALIGN_CENTER);
	}

	// Optional frosted white RGB Histogram card
	if (sEdParams.showHist) {
		const float hx = cx + cw - 118.0f, hy = cy + ch - 56.0f, hw = 106.0f, hh = 46.0f;
		edSoftShadow(hx, hy, hw, hh, 6.0f, 3.0f, 26.0f);
		edRoundRect(hx, hy, hw, hh, 6.0f, rgba(255, 255, 255, 242));
		edRoundBorder(hx, hy, hw, hh, 6.0f, 1.0f, edBorder());
		int maxBin = 1;
		for (int c = 0; c < 3; c++)
			for (int i = 0; i < 64; i++)
				if (sEdHist[c][i] > maxBin) maxBin = sEdHist[c][i];
		const u32 cols[3] = {rgba(220, 68, 68, 125), rgba(34, 175, 90, 125), rgba(59, 130, 246, 125)};
		for (int i = 0; i < 64; i++) {
			for (int c = 0; c < 3; c++) {
				const float bh = ((float)sEdHist[c][i] / (float)maxBin) * (hh - 12.0f);
				gfx::rect(hx + 5.0f + i * 1.5f, hy + hh - 4.0f - bh, 1.5f, bh, cols[c]);
			}
		}
		if (sEdClipLow > 20) edFillCircle(hx + 6.0f, hy + 6.0f, 2.5f, rgba(37, 99, 235, 230));
		if (sEdClipHigh > 20) edFillCircle(hx + hw - 6.0f, hy + 6.0f, 2.5f, rgba(220, 38, 38, 230));
	}

	// Clean white right inspector sidebar with hairline border
	gfx::rect(L.sideX, L.sideY, L.sideW, L.sideH, edSurface());
	gfx::rect(L.sideX, L.sideY, 1.0f, L.sideH, edBorder());

	const float x0 = L.innerX, iw = L.innerW;
	if (sEdTool == PT_CROP) {
		gfx::textPlain("Crop & Transform", x0, L.sideY + 12.0f, 0.30f, edInk(), ALIGN_LEFT);

		// Card 1: Aspect Ratio
		const float c1y = L.sideY + 32.0f, c1h = 74.0f;
		edRoundRect(x0, c1y, iw, c1h, 7.0f, edCardBg());
		edRoundBorder(x0, c1y, iw, c1h, 7.0f, 1.0f, edCardBorder());
		gfx::textPlain("ASPECT RATIO", x0 + 9.0f, c1y + 7.0f, 0.21f, edMuted(), ALIGN_LEFT);
		static const char* const kAsp[5] = {"Free", "16:9", "4:3", "1:1", "9:16"};
		const float bw = (iw - 28.0f) / 3.0f;
		for (int i = 0; i < 5; i++) {
			edBtn(x0 + 9.0f + (i % 3) * (bw + 5.0f), c1y + 21.0f + (i / 3) * 26.0f, bw, 21.0f,
			      kAsp[i], sEdAspect == i, false, -1, nullptr, EBS_SECONDARY, 5.0f);
		}

		// Card 2: Transform
		const float c2y = c1y + c1h + 10.0f, c2h = 76.0f;
		edRoundRect(x0, c2y, iw, c2h, 7.0f, edCardBg());
		edRoundBorder(x0, c2y, iw, c2h, 7.0f, 1.0f, edCardBorder());
		gfx::textPlain("TRANSFORM", x0 + 9.0f, c2y + 7.0f, 0.21f, edMuted(), ALIGN_LEFT);
		const float hw = (iw - 23.0f) * 0.5f;
		edBtn(x0 + 9.0f, c2y + 21.0f, hw, 22.0f, "Rotate 90", false, false, -1, "Rotate clockwise 90 degrees", EBS_SECONDARY, 5.0f);
		edBtn(x0 + 14.0f + hw, c2y + 21.0f, hw, 22.0f, "Flip H", sEdParams.flipH, false, -1, "Mirror horizontally", EBS_SECONDARY, 5.0f);
		edBtn(x0 + 9.0f, c2y + 47.0f, hw, 22.0f, "Flip V", sEdParams.flipV, false, -1, "Mirror vertically", EBS_SECONDARY, 5.0f);
		edBtn(x0 + 14.0f + hw, c2y + 47.0f, hw, 22.0f, "Reset", false, false, -1, "Restore full image frame", EBS_SECONDARY, 5.0f);

		edFitPlain("Drag the corner handles to crop.", x0 + iw * 0.5f, L.sideY + L.sideH - 19.0f, 0.21f, iw, edMuted(), ALIGN_CENTER);
	} else if (sEdTool == PT_MARKUP) {
		gfx::textPlain("Markup", x0, L.sideY + 12.0f, 0.30f, edInk(), ALIGN_LEFT);

		// Card 1: Tools
		const float c1y = L.sideY + 32.0f, c1h = 100.0f;
		edRoundRect(x0, c1y, iw, c1h, 7.0f, edCardBg());
		edRoundBorder(x0, c1y, iw, c1h, 7.0f, 1.0f, edCardBorder());
		gfx::textPlain("TOOLS", x0 + 9.0f, c1y + 7.0f, 0.21f, edMuted(), ALIGN_LEFT);
		static const char* const kMk[6] = {"Pencil", "Highlight", "Eraser", "Line", "Arrow", "Box"};
		static const int kMkIc[6] = {EI_MARKUP, EI_HIGHLIGHT, EI_ERASER, EI_LINE, EI_ARROW, EI_BOX};
		static const char* const kMkTip[6] = {
			"Freehand pencil (Shift = line)",
			"Translucent highlighter marker",
			"Erase markup strokes only",
			"Draw straight line",
			"Draw callout arrow",
			"Draw rectangle callout"
		};
		const float bw = (iw - 23.0f) * 0.5f;
		for (int i = 0; i < 6; i++) {
			edBtn(x0 + 9.0f + (i & 1) * (bw + 5.0f), c1y + 21.0f + (i >> 1) * 25.0f, bw, 21.0f,
			      kMk[i], sEdMarkupKind == i, false, kMkIc[i], kMkTip[i], EBS_SECONDARY, 5.0f);
		}

		// Card 2: Color & Brush Size
		const float c2y = c1y + c1h + 10.0f, c2h = 84.0f;
		edRoundRect(x0, c2y, iw, c2h, 7.0f, edCardBg());
		edRoundBorder(x0, c2y, iw, c2h, 7.0f, 1.0f, edCardBorder());
		char colLbl[32];
		snprintf(colLbl, sizeof colLbl, "INK  %s", kMarkupColorsName[sEdColorIdx & 3]);
		gfx::textPlain(colLbl, x0 + 9.0f, c2y + 7.0f, 0.21f, edMuted(), ALIGN_LEFT);
		for (int i = 0; i < 4; i++) {
			const float scx = x0 + 19.0f + i * 26.0f, scy = c2y + 30.0f;
			if (sEdColorIdx == i) edRoundBorder(scx - 10.5f, scy - 10.5f, 21.0f, 21.0f, 10.5f, 1.6f, edAccent());
			edFillCircle(scx, scy, 8.2f, edSurface());
			edFillCircle(scx, scy, 7.0f, kMarkupColors[i]);
			if (i == 3) edRoundBorder(scx - 7.0f, scy - 7.0f, 14.0f, 14.0f, 7.0f, 0.8f, rgba(0, 0, 0, 45));
		}
		gfx::textPlain("BRUSH SIZE", x0 + 9.0f, c2y + 49.0f, 0.21f, edMuted(), ALIGN_LEFT);
		char szVal[16];
		snprintf(szVal, sizeof szVal, "%d px", (int)sEdBrushSize);
		gfx::textPlain(szVal, x0 + iw - 9.0f, c2y + 49.0f, 0.22f, edAccent(), ALIGN_RIGHT);
		edSliderTrack(x0 + 9.0f, c2y + 66.0f, iw - 18.0f, 4.0f, clampf((sEdBrushSize - 2.0f) / 28.0f, 0.0f, 1.0f), false);

		edBtn(x0, L.sideY + L.sideH - 32.0f, iw, 22.0f, "Clear Markup", false, sEdStrokes.empty(), EI_ERASER, "Remove all markup strokes", EBS_SECONDARY, 5.5f);
	} else if (sEdTool == PT_FILTERS) {
		gfx::textPlain("Filters", x0, L.sideY + 12.0f, 0.30f, edInk(), ALIGN_LEFT);
		const float c1y = L.sideY + 32.0f, c1h = 172.0f;
		edRoundRect(x0, c1y, iw, c1h, 7.0f, edCardBg());
		edRoundBorder(x0, c1y, iw, c1h, 7.0f, 1.0f, edCardBorder());
		gfx::textPlain("PRESETS", x0 + 9.0f, c1y + 7.0f, 0.21f, edMuted(), ALIGN_LEFT);
		const float bw = (iw - 23.0f) * 0.5f;
		for (int i = 0; i < 11; i++) {
			edBtn(x0 + 9.0f + (i & 1) * (bw + 5.0f), c1y + 21.0f + (i >> 1) * 24.5f, bw, 20.5f,
			      kFilterNames[i], sEdParams.filterId == i, false, -1, nullptr, EBS_SECONDARY, 5.0f);
		}
	} else {
		gfx::textPlain("Color Adjustments", x0, L.sideY + 12.0f, 0.30f, edInk(), ALIGN_LEFT);
		const float listTop = L.sideY + 32.0f, listH = L.sideH - 72.0f;
		edRoundRect(x0, listTop, iw, listH, 7.0f, edCardBg());
		edRoundBorder(x0, listTop, iw, listH, 7.0f, 1.0f, edCardBorder());
		gfx::setClip(x0 + 1.0f, listTop + 2.0f, iw - 2.0f, listH - 4.0f);
		for (int i = 0; i < 12; i++) {
			const float sy0 = listTop + 8.0f + i * 28.0f - sEdColorScroll;
			if (sy0 + 26.0f < listTop || sy0 > listTop + listH) continue;
			const int vInt = (int)std::lround(sEdParams.sliders[i]);
			gfx::textPlain(kSliderNames[i], x0 + 9.0f, sy0, 0.23f, edInk(), ALIGN_LEFT);
			char val[16];
			if (vInt == 0) snprintf(val, sizeof val, "0");
			else snprintf(val, sizeof val, "%+d", vInt);
			gfx::textPlain(val, x0 + iw - 9.0f, sy0, 0.23f, vInt == 0 ? edMuted() : edAccent(), ALIGN_RIGHT);
			const float t = clampf((sEdParams.sliders[i] + 100.0f) / 200.0f, 0.0f, 1.0f);
			edSliderTrack(x0 + 9.0f, sy0 + 13.0f, iw - 18.0f, 4.0f, t, true);
		}
		gfx::clearClip();
		const float contentH = 12.0f * 28.0f + 12.0f;
		if (contentH > listH) {
			const float maxScroll = contentH - listH;
			const float trackH = listH - 12.0f;
			const float thumbH = fmaxf(20.0f, trackH * (listH / contentH));
			const float thumbY = listTop + 6.0f + (trackH - thumbH) * clampf(sEdColorScroll / fmaxf(1.0f, maxScroll), 0.0f, 1.0f);
			edRoundRect(x0 + iw - 4.5f, thumbY, 2.5f, thumbH, 1.25f, rgba(148, 163, 184, 165));
		}
		edBtn(x0, L.sideY + L.sideH - 32.0f, iw, 22.0f, "Reset All", false, false, -1, "Double-click any slider to reset it", EBS_SECONDARY, 5.5f);
	}

	// Clean White Rounded Save Modal
	if (sEdSaveModal) {
		gfx::rect(wx, wy, ww, wh, rgba(15, 23, 42, 115));
		edSoftShadow(L.saveMx, L.saveMy, L.saveMw, L.saveMh, 9.5f, 8.0f, 52.0f);
		edRoundRect(L.saveMx, L.saveMy, L.saveMw, L.saveMh, 9.5f, edSurface());
		edRoundBorder(L.saveMx, L.saveMy, L.saveMw, L.saveMh, 9.5f, 1.0f, edBorder());
		gfx::textPlain("Save Screenshot", L.saveMx + 16.0f, L.saveMy + 12.0f, 0.31f, edInk(), ALIGN_LEFT);
		gfx::rect(L.saveMx, L.saveMy + 34.0f, L.saveMw, 1.0f, edDividerSoft());
		edBtn(L.saveMx + 16.0f, L.saveMy + 46.0f, L.saveMw - 32.0f, 26.0f, "Save as Copy", true, false, EI_SAVE, nullptr, EBS_PRIMARY, 6.0f);
		const float bw = (L.saveMw - 40.0f) * 0.5f;
		edBtn(L.saveMx + 16.0f, L.saveMy + 80.0f, bw, 25.0f, "Overwrite", false, false, -1, nullptr, EBS_SECONDARY, 6.0f);
		edBtn(L.saveMx + 24.0f + bw, L.saveMy + 80.0f, bw, 25.0f, "Cancel", false, false, -1, nullptr, EBS_SECONDARY, 6.0f);
	}

	// Clean White Rounded Export Modal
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
		gfx::rect(wx, wy, ww, wh, rgba(15, 23, 42, 120));
		const float px = L.expMx, py = L.expMy, pw = L.expMw, ph = L.expMh;
		edSoftShadow(px, py, pw, ph, 10.0f, 9.0f, 56.0f);
		edRoundRect(px, py, pw, ph, 10.0f, edSurface());
		edRoundBorder(px, py, pw, ph, 10.0f, 1.0f, edBorder());
		gfx::textPlain("Export Screenshot", px + 16.0f, py + 11.0f, 0.31f, edInk(), ALIGN_LEFT);
		gfx::rect(px, py + 33.0f, pw, 1.0f, edDividerSoft());

		// Format cards
		static const char* const kFmtL[3] = {"PNG", "JPEG", "WEBP"};
		static const char* const kFmtS[3] = {"Lossless / HDR", "Compact 8-bit", "Modern 8-bit"};
		const float fw = (pw - 44.0f) / 3.0f;
		for (int i = 0; i < 3; i++) {
			const bool dis = sEdHdr16 && i != photo_io::FMT_PNG;
			const bool act = photo_io::effectiveFormat((photo_io::ExportFormat)sEdExpFmt, sEdHdr16) == i;
			const float fx = px + 16.0f + i * (fw + 6.0f), fy = py + 43.0f;
			edRoundRect(fx, fy, fw, 38.0f, 6.5f, dis ? edCardBg() : (act ? edAccentSoft() : edSurface()));
			edRoundBorder(fx, fy, fw, 38.0f, 6.5f, act ? 1.4f : 1.0f, dis ? edCardBorder() : (act ? edAccent() : edBorder()));
			gfx::textPlain(kFmtL[i], fx + fw * 0.5f, fy + 6.5f, 0.28f, dis ? edDisabledInk() : (act ? edAccent() : edInk()), ALIGN_CENTER);
			edFitPlain(dis ? "8-bit only" : kFmtS[i], fx + fw * 0.5f, fy + 22.0f, 0.20f, fw - 8.0f, dis ? edDisabledInk() : edMuted(), ALIGN_CENTER);
		}

		// HDR 16-bit row with real capsule toggle switch
		const float hRy = py + 89.0f;
		edRoundRect(px + 16.0f, hRy, pw - 32.0f, 28.0f, 6.5f, edCardBg());
		edRoundBorder(px + 16.0f, hRy, pw - 32.0f, 28.0f, 6.5f, 1.0f, edCardBorder());
		gfx::textPlain("HDR (16-bit PNG)", px + 26.0f, hRy + 4.5f, 0.23f, edInk(), ALIGN_LEFT);
		gfx::textPlain(sEdHdr16 ? "Rec.2020 PQ metadata enabled" : "Standard 8-bit SDR output", px + 26.0f, hRy + 16.0f, 0.19f, edMuted(), ALIGN_LEFT);
		const float swX = px + pw - 52.0f, swY = hRy + 7.0f, swW = 28.0f, swH = 14.0f;
		edRoundRect(swX, swY, swW, swH, 7.0f, sEdHdr16 ? edAccent() : edBorderStrong());
		const float kcx = sEdHdr16 ? (swX + swW - 7.0f) : (swX + 7.0f);
		edFillCircle(kcx, swY + 7.5f, 5.4f, rgba(15, 23, 42, 35));
		edFillCircle(kcx, swY + 7.0f, 5.3f, edSurface());

		// Resolution chip row
		static const char* const kResL[6] = {"Orig", "4K", "1440p", "1080p", "720p", "50%"};
		int ow = 0, oh = 0;
		edTargetExportSize(&ow, &oh);
		char rDim[32];
		snprintf(rDim, sizeof rDim, "%dx%d", ow, oh);
		gfx::textPlain("RESOLUTION", px + 16.0f, py + 126.0f, 0.20f, edMuted(), ALIGN_LEFT);
		gfx::textPlain(rDim, px + pw - 16.0f, py + 126.0f, 0.21f, edMuted(), ALIGN_RIGHT);
		const float cwChip = (pw - 52.0f) / 6.0f;
		for (int i = 0; i < 6; i++) {
			edBtn(px + 16.0f + i * (cwChip + 4.0f), py + 139.0f, cwChip, 20.0f, kResL[i], sEdExpRes == i, false, -1, nullptr, EBS_SECONDARY, 4.5f);
		}

		// Compression slider & EST size pill
		char szStr[32], cLbl[32], estLbl[40];
		galFormatSize((unsigned long long)sEdExpEstBytes, szStr, sizeof szStr);
		snprintf(cLbl, sizeof cLbl, "COMPRESSION  %d%%", sEdExpComp);
		snprintf(estLbl, sizeof estLbl, "EST %s", szStr);
		gfx::textPlain(cLbl, px + 16.0f, py + 169.0f, 0.20f, edMuted(), ALIGN_LEFT);
		const float epw = gfx::textWidth(estLbl, 0.21f) + 12.0f;
		edRoundRect(px + pw - 16.0f - epw, py + 166.0f, epw, 15.0f, 7.5f, edAccentSoft());
		gfx::textPlain(estLbl, px + pw - 16.0f - epw * 0.5f, edTextMidY(py + 166.0f, 15.0f, 0.21f), 0.21f, edAccent(), ALIGN_CENTER);
		edSliderTrack(px + 16.0f, py + 186.0f, pw - 32.0f, 4.0f, sEdExpComp / 100.0f, false);
		gfx::textPlain("Low", px + 16.0f, py + 194.0f, 0.18f, edMuted(), ALIGN_LEFT);
		gfx::textPlain("Balanced", px + pw * 0.5f, py + 194.0f, 0.18f, edMuted(), ALIGN_CENTER);
		gfx::textPlain("Max", px + pw - 16.0f, py + 194.0f, 0.18f, edMuted(), ALIGN_RIGHT);

		// Footer divider & buttons
		gfx::rect(px, py + ph - 40.0f, pw, 1.0f, edDividerSoft());
		edBtn(px + pw - 178.0f, py + ph - 32.0f, 68.0f, 24.0f, "Cancel", false, false, -1, nullptr, EBS_SECONDARY, 5.5f);
		edBtn(px + pw - 102.0f, py + ph - 32.0f, 86.0f, 24.0f, "Export...", true, sEdAwaitingDialog, EI_EXPORT, nullptr, EBS_PRIMARY, 5.5f);
	}

	// Crisp dark-slate floating tooltip pill
	if (sEdTooltip && !sEdSaveModal && !sEdExportModal) {
		const float tw = gfx::textWidth(sEdTooltip, 0.22f) + 14.0f;
		const float tx0 = clampf(sEdTipX - tw * 0.5f, wx + 6.0f, wx + ww - tw - 6.0f);
		const float ty0 = clampf(sEdTipY, wy + 4.0f, wy + wh - 22.0f);
		edSoftShadow(tx0, ty0, tw, 16.0f, 5.0f, 2.5f, 36.0f);
		edRoundRect(tx0, ty0, tw, 16.0f, 5.0f, rgba(30, 41, 59, 248));
		gfx::textPlain(sEdTooltip, tx0 + tw * 0.5f, edTextMidY(ty0, 16.0f, 0.22f), 0.22f, WHITE, ALIGN_CENTER);
	}

	if (sEdToastT > 0.0f && sEdToast[0]) {
		const float tw = gfx::textWidth(sEdToast, 0.26f) + 20.0f;
		const float tx0 = wx + (ww - tw) * 0.5f, ty0 = wy + wh - 30.0f;
		edSoftShadow(tx0, ty0, tw, 20.0f, 10.0f, 3.0f, 40.0f);
		edRoundRect(tx0, ty0, tw, 20.0f, 10.0f, rgba(30, 41, 59, 248));
		gfx::textPlain(sEdToast, wx + ww * 0.5f, edTextMidY(ty0, 20.0f, 0.26f), 0.26f, WHITE, ALIGN_CENTER);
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
	const EdLayout L = edComputeLayout(wx, wy, ww, wh);

	if (in.editorCmd & 1) edDoUndo();
	if (in.editorCmd & 2) edDoRedo();
	if (in.editorCmd & 8) edZoomAt(sEdZoom * 1.2f, (float)in.tx, (float)in.ty, wx, wy, ww, wh);
	if (in.editorCmd & 16) edZoomAt(sEdZoom / 1.2f, (float)in.tx, (float)in.ty, wx, wy, ww, wh);

	// Modals
	if (sEdSaveModal) {
		if ((in.down & KEY_B) || (in.editorCmd & 32)) { sEdSaveModal = false; return; }
		if (tap) {
			const float bw = (L.saveMw - 40.0f) * 0.5f;
			if (in.tx >= L.saveMx + 16.0f && in.tx <= L.saveMx + L.saveMw - 16.0f && in.ty >= L.saveMy + 46.0f && in.ty <= L.saveMy + 72.0f) {
				edSaveCopyOrOverwrite(false);
			} else if (in.ty >= L.saveMy + 80.0f && in.ty <= L.saveMy + 105.0f) {
				if (in.tx >= L.saveMx + 16.0f && in.tx <= L.saveMx + 16.0f + bw) edSaveCopyOrOverwrite(true);
				else if (in.tx >= L.saveMx + 24.0f + bw && in.tx <= L.saveMx + L.saveMw - 16.0f) sEdSaveModal = false;
			}
		}
		return;
	}
	if (sEdExportModal) {
		if ((in.down & KEY_B) || (in.editorCmd & 32)) { sEdExportModal = false; return; }
		const float px = L.expMx, py = L.expMy, pw = L.expMw, ph = L.expMh;
		if (tap) {
			if (in.ty >= py + 43.0f && in.ty <= py + 81.0f) {
				const float fw = (pw - 44.0f) / 3.0f;
				for (int i = 0; i < 3; i++) {
					if (in.tx >= px + 16.0f + i * (fw + 6.0f) && in.tx <= px + 16.0f + i * (fw + 6.0f) + fw) {
						if (!sEdHdr16 || i == photo_io::FMT_PNG) {
							sEdExpFmt = i;
							sEdExpEstDirty = true;
							audio::click(0.45f);
						}
					}
				}
			} else if (in.tx >= px + 16.0f && in.tx <= px + pw - 16.0f && in.ty >= py + 89.0f && in.ty <= py + 117.0f) {
				sEdHdr16 = !sEdHdr16;
				if (sEdHdr16) sEdExpFmt = photo_io::FMT_PNG;
				sEdExpEstDirty = true;
				audio::click(0.45f);
			} else if (in.ty >= py + 139.0f && in.ty <= py + 159.0f) {
				const float cwChip = (pw - 52.0f) / 6.0f;
				for (int i = 0; i < 6; i++) {
					if (in.tx >= px + 16.0f + i * (cwChip + 4.0f) && in.tx <= px + 16.0f + i * (cwChip + 4.0f) + cwChip) {
						sEdExpRes = i;
						sEdExpEstDirty = true;
						audio::click(0.45f);
						break;
					}
				}
			} else if (in.ty >= py + ph - 32.0f && in.ty <= py + ph - 8.0f) {
				if (in.tx >= px + pw - 178.0f && in.tx <= px + pw - 110.0f) {
					sEdExportModal = false;
				} else if (in.tx >= px + pw - 102.0f && in.tx <= px + pw - 16.0f) {
					const photo_io::ExportFormat ef = photo_io::effectiveFormat((photo_io::ExportFormat)sEdExpFmt, sEdHdr16);
					char defName[160];
					snprintf(defName, sizeof defName, "%s_export%s", sEdStem, photo_io::formatExt(ef));
					sEdAwaitingDialog = true;
					photo_io::showSaveDialog(defName, ef);
				}
			}
		}
		if (in.touching && in.tx >= px + 12.0f && in.tx <= px + pw - 12.0f && in.ty >= py + 178.0f && in.ty <= py + 198.0f) {
			const int nc = (int)std::lround(clampf((in.tx - (px + 16.0f)) / (pw - 32.0f), 0.0f, 1.0f) * 100.0f);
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

	// Toolbar click handling (exact match to EdLayout)
	if (tap && in.ty >= wy && in.ty <= wy + L.topH) {
		if (in.tx >= L.backX && in.tx <= L.backX + L.backW) { galRescan(sEdPath); goTo(SCREEN_GALLERY, -1); return; }
		if (in.ty >= L.segY && in.ty <= L.segY + L.segH && in.tx >= L.segX && in.tx <= L.segX + L.segW) {
			const int idx = (int)((in.tx - (L.segX + 2.0f)) / L.segBtnW);
			if (idx >= 0 && idx < 4) {
				sEdTool = idx;
				sEdDirty = true;
				audio::click(0.45f);
				return;
			}
		}
		for (int i = 0; i < 7; i++) {
			const float ux = edUtilBtnX(L, i);
			if (in.tx >= ux && in.tx <= ux + L.utilW) {
				if (i == 0) edDoUndo();
				else if (i == 1) edDoRedo();
				else if (i == 2) sEdCompareHeld = true;
				else if (i == 3) { sEdZoom = 1.0f; sEdPanX = sEdPanY = 0.0f; }
				else if (i == 4) edZoomAt(2.0f, L.canvasX + L.canvasW * 0.5f, L.canvasY + L.canvasH * 0.5f, wx, wy, ww, wh);
				else if (i == 5) { edPushUndo(); sEdParams.stampOn = !sEdParams.stampOn; sEdDirty = true; }
				else if (i == 6) sEdParams.showHist = !sEdParams.showHist;
				return;
			}
		}
		if (in.tx >= L.saveX && in.tx <= L.saveX + L.saveW) { sEdSaveModal = true; return; }
		if (in.tx >= L.exportX && in.tx <= L.exportX + L.exportW) { sEdExportModal = true; sEdExpEstDirty = true; return; }
	}

	float cx, cy, cw, ch, sx, sy, sw, sh;
	edCanvasRect(wx, wy, ww, wh, &cx, &cy, &cw, &ch, &sx, &sy, &sw, &sh);

	// Floating zoom pill clicks
	if (tap && in.tx >= L.zoomX && in.tx <= L.zoomX + L.zoomW && in.ty >= L.zoomY && in.ty <= L.zoomY + L.zoomH) {
		if (in.tx <= L.zoomX + 24.0f) edZoomAt(sEdZoom / 1.25f, cx + cw * 0.5f, cy + ch * 0.5f, wx, wy, ww, wh);
		else if (in.tx >= L.zoomX + L.zoomW - 24.0f) edZoomAt(sEdZoom * 1.25f, cx + cw * 0.5f, cy + ch * 0.5f, wx, wy, ww, wh);
		return;
	}

	// Cursor-centered zoom & smooth clamped middle-click / Space+drag pan
	if (in.wheel != 0) {
		if (in.tx >= cx && in.tx <= cx + cw) {
			edZoomAt(sEdZoom * (in.wheel > 0 ? 1.18f : 0.85f), (float)in.tx, (float)in.ty, wx, wy, ww, wh);
		} else if (sEdTool == PT_COLOR) {
			sEdColorScroll = clampf(sEdColorScroll - in.wheel * 24.0f, 0.0f, fmaxf(0.0f, 12 * 28.0f - (L.sideH - 80.0f)));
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

	// Sidebar interactions (exact match to EdLayout)
	const float x0 = L.innerX, iw = L.innerW;
	if (sEdTool == PT_CROP && tap && in.tx >= L.sideX) {
		const float c1y = L.sideY + 32.0f, c1h = 74.0f;
		const float bw = (iw - 28.0f) / 3.0f;
		for (int i = 0; i < 5; i++) {
			const float bx = x0 + 9.0f + (i % 3) * (bw + 5.0f), by = c1y + 21.0f + (i / 3) * 26.0f;
			if (in.tx >= bx && in.tx <= bx + bw && in.ty >= by && in.ty <= by + 21.0f) { edApplyAspectPreset(i); return; }
		}
		const float c2y = c1y + c1h + 10.0f;
		const float hw = (iw - 23.0f) * 0.5f;
		if (in.ty >= c2y + 21.0f && in.ty <= c2y + 43.0f) {
			if (in.tx < x0 + 11.5f + hw) { edPushUndo(); sEdParams.rot90 = (sEdParams.rot90 + 1) & 3; sEdDirty = true; }
			else { edPushUndo(); sEdParams.flipH = !sEdParams.flipH; sEdDirty = true; }
			sEdExpEstDirty = true;
		} else if (in.ty >= c2y + 47.0f && in.ty <= c2y + 69.0f) {
			if (in.tx < x0 + 11.5f + hw) { edPushUndo(); sEdParams.flipV = !sEdParams.flipV; sEdDirty = true; }
			else { edPushUndo(); sEdParams.cx0 = 0; sEdParams.cy0 = 0; sEdParams.cx1 = 1; sEdParams.cy1 = 1; sEdAspect = 0; sEdDirty = true; }
			sEdExpEstDirty = true;
		}
	} else if (sEdTool == PT_MARKUP && in.tx >= L.sideX) {
		const float c1y = L.sideY + 32.0f, c1h = 100.0f;
		const float c2y = c1y + c1h + 10.0f;
		if (tap) {
			const float bw = (iw - 23.0f) * 0.5f;
			for (int i = 0; i < 6; i++) {
				const float bx = x0 + 9.0f + (i & 1) * (bw + 5.0f), by = c1y + 21.0f + (i >> 1) * 25.0f;
				if (in.tx >= bx && in.tx <= bx + bw && in.ty >= by && in.ty <= by + 21.0f) { sEdMarkupKind = i; return; }
			}
			for (int i = 0; i < 4; i++) {
				const float scx = x0 + 19.0f + i * 26.0f, scy = c2y + 30.0f;
				if (fabsf(in.tx - scx) <= 11.0f && fabsf(in.ty - scy) <= 11.0f) { sEdColorIdx = i; return; }
			}
			if (in.ty >= L.sideY + L.sideH - 32.0f && in.ty <= L.sideY + L.sideH - 10.0f && !sEdStrokes.empty()) {
				edPushUndo(); sEdStrokes.clear(); sEdDirty = true; sEdExpEstDirty = true; return;
			}
		}
		if (in.touching && in.ty >= c2y + 58.0f && in.ty <= c2y + 78.0f) {
			sEdBrushSize = 2.0f + clampf((in.tx - (x0 + 9.0f)) / (iw - 18.0f), 0.0f, 1.0f) * 28.0f;
		}
	} else if (sEdTool == PT_FILTERS && tap && in.tx >= L.sideX) {
		const float c1y = L.sideY + 32.0f;
		const float bw = (iw - 23.0f) * 0.5f;
		for (int i = 0; i < 11; i++) {
			const float bx = x0 + 9.0f + (i & 1) * (bw + 5.0f), by = c1y + 21.0f + (i >> 1) * 24.5f;
			if (in.tx >= bx && in.tx <= bx + bw && in.ty >= by && in.ty <= by + 20.5f) {
				edPushUndo();
				sEdParams.filterId = i;
				sEdDirty = true;
				sEdExpEstDirty = true;
				audio::click(0.45f);
				return;
			}
		}
	} else if (sEdTool == PT_COLOR) {
		const float listTop = L.sideY + 32.0f, listH = L.sideH - 72.0f;
		if (tap && in.tx >= L.sideX && in.ty >= L.sideY + L.sideH - 32.0f && in.ty <= L.sideY + L.sideH - 10.0f) { edResetAll(); return; }
		if (tap && in.tx >= L.sideX && in.ty >= listTop && in.ty <= listTop + listH) {
			const int idx = (int)((in.ty - (listTop + 8.0f) + sEdColorScroll) / 28.0f);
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
			const float v01 = clampf((in.tx - (x0 + 9.0f)) / (iw - 18.0f), 0.0f, 1.0f);
			sEdParams.sliders[sEdActiveSlider] = v01 * 200.0f - 100.0f;
			sEdDirty = true;
			sEdExpEstDirty = true;
		}
		if (release) sEdActiveSlider = -1;
	}
}
#endif
