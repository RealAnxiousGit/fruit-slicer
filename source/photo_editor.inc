// Desktop-exclusive (Windows & Linux) Built-in Screenshot Photo Editor. Included by source/main.cpp under #if PORT_GALLERY.
#if PORT_GALLERY
#include <algorithm>
#include <string>
#include <vector>
#include "photo_io.h"

enum PhotoTool { PT_CROP = 0, PT_MARKUP = 1, PT_FILTERS = 2, PT_COLOR = 3 };
enum MarkupKind {
	MK_PENCIL = 0, MK_HIGHLIGHT = 1, MK_ERASER = 2, MK_LINE = 3,
	MK_ARROW = 4, MK_BOX = 5, MK_TEXT = 6, MK_SELECT = 7
};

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
	float size = 6.0f;  // normalized to 1000px image width (for text: font height)
	std::vector<MarkupPt> pts;
	std::string text;
	float offU = 0.0f, offV = 0.0f;
	float scaleX = 1.0f, scaleY = 1.0f;
	float rot = 0.0f;  // radians, rotated around item center in pixel space
};

struct EditorSnap {
	PhotoParams params;
	std::vector<MarkupStroke> strokes;
};

static char sEdPath[512];
static char sEdStem[128];
static photo_io::ImageRGBA16 sEdSrcFull;
static photo_io::ImageRGBA16 sEdSrcProxy;
static photo_io::ImageRGBA16 sEdGradedBase;
static photo_io::ImageRGBA16 sEdBakedProxy;
static std::vector<uint8_t> sEdPreviewRGBA;
static std::vector<uint8_t> sEdBaseRGBA;
static std::vector<uint8_t> sEdMarkupLayer;
static std::vector<uint8_t> sEdHlMask;
static std::vector<uint8_t> sEdLiveSkipMask;
static void* sEdPreviewTex[2] = {nullptr, nullptr};
static int sEdPrevTexIdx = 0;
static void* sEdOrigTex = nullptr;
static int sEdPrevW = 0, sEdPrevH = 0;
static bool sEdBaseDirty = true;
static bool sEdMarkupDirty = true;
static bool sEdHistDirty = true;
static bool sEdLiveBaked = false;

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

// Live Sans-Serif text editing state
static int sEdEditTextIdx = -1;
static int sEdTextCaret = 0;
static int sEdTextSelAnchor = 0;
static bool sEdTextSelecting = false;
static bool sEdTextCtxOpen = false;
static float sEdTextCtxX = 0.0f, sEdTextCtxY = 0.0f;
static float sEdCaretBlinkT = 0.0f;
static float sEdLastClickT = -10.0f;
static float sEdLastClickX = -999.0f, sEdLastClickY = -999.0f;
static int sEdLastClickHit = -1;
static bool sEdTextEditUndoPending = false;

// Eraser drag state (carves/splits real strokes; never stores MK_ERASER mask strokes)
static bool sEdErasing = false;
static bool sEdEraseUndoPending = false;
static float sEdEraseLastX = 0.0f, sEdEraseLastY = 0.0f;

// Selector / Free Transform state
static std::vector<int> sEdSelIds;
static int sEdSelDrag = 0;  // 0 none, 1 move, 2 rotate, 3..6 corners TL/TR/BL/BR, 7 marquee, 8..11 edges T/R/B/L
static std::vector<MarkupStroke> sEdSelOrigStrokes;
static float sEdSelPivotX = 0.0f, sEdSelPivotY = 0.0f;
static float sEdSelHW = 0.0f, sEdSelHH = 0.0f;
static float sEdSelOrigPivX = 0.0f, sEdSelOrigPivY = 0.0f;
static float sEdSelOrigHW = 0.0f, sEdSelOrigHH = 0.0f;
static float sEdSelRot = 0.0f;
static float sEdSelOrigRot = 0.0f;
static float sEdSelDragStartAng = 0.0f;
static float sEdSelDragStartX = 0.0f, sEdSelDragStartY = 0.0f;
static float sEdSelAnchorLX = 0.0f, sEdSelAnchorLY = 0.0f;
static float sEdSelAnchorWX = 0.0f, sEdSelAnchorWY = 0.0f;
static float sEdSelStartLX = 0.0f, sEdSelStartLY = 0.0f;
static float sEdMarqX0 = 0.0f, sEdMarqY0 = 0.0f, sEdMarqX1 = 0.0f, sEdMarqY1 = 0.0f;
static bool sEdSelUndoPending = false;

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

static void edCommitTextEdit() {
	if (sEdEditTextIdx < 0) return;
	port::textEdStop();
	sEdTextSelecting = false;
	sEdTextCtxOpen = false;
	sEdTextEditUndoPending = false;
	if (sEdEditTextIdx >= 0 && sEdEditTextIdx < (int)sEdStrokes.size()) {
		if (sEdStrokes[sEdEditTextIdx].text.empty()) {
			sEdStrokes.erase(sEdStrokes.begin() + sEdEditTextIdx);
			sEdSelIds.clear();
		}
	}
	sEdEditTextIdx = -1;
	sEdTextCaret = sEdTextSelAnchor = 0;
	sEdLiveBaked = false;
	sEdMarkupDirty = true;
}

static void edStartTextEdit(int idx, bool selectAll) {
	if (idx < 0 || idx >= (int)sEdStrokes.size() || sEdStrokes[idx].kind != MK_TEXT) return;
	sEdEditTextIdx = idx;
	sEdSelIds = {idx};
	sEdColorIdx = sEdStrokes[idx].colorIdx & 3;
	sEdBrushSize = clampf(sEdStrokes[idx].size, 2.0f, 30.0f);
	const int len = (int)sEdStrokes[idx].text.size();
	sEdTextSelAnchor = selectAll ? 0 : len;
	sEdTextCaret = len;
	sEdCaretBlinkT = 0.0f;
	sEdTextCtxOpen = false;
	sEdTextEditUndoPending = true;
	sEdLiveBaked = false;
	sEdMarkupDirty = true;
	port::textEdStart();
}

static void edDoUndo() {
	edCommitTextEdit();
	if (sEdUndo.empty()) return;
	sEdRedo.push_back({sEdParams, sEdStrokes});
	const EditorSnap snap = sEdUndo.back();
	sEdUndo.pop_back();
	const bool paramsChanged = (memcmp(&sEdParams, &snap.params, sizeof(PhotoParams)) != 0);
	sEdParams = snap.params;
	sEdStrokes = snap.strokes;
	sEdSelIds.clear();
	if (paramsChanged) sEdBaseDirty = true;
	sEdMarkupDirty = true;
	sEdHistDirty = true;
	sEdExpEstDirty = true;
	audio::click(0.45f);
}

static void edDoRedo() {
	edCommitTextEdit();
	if (sEdRedo.empty()) return;
	sEdUndo.push_back({sEdParams, sEdStrokes});
	const EditorSnap snap = sEdRedo.back();
	sEdRedo.pop_back();
	const bool paramsChanged = (memcmp(&sEdParams, &snap.params, sizeof(PhotoParams)) != 0);
	sEdParams = snap.params;
	sEdStrokes = snap.strokes;
	sEdSelIds.clear();
	if (paramsChanged) sEdBaseDirty = true;
	sEdMarkupDirty = true;
	sEdHistDirty = true;
	sEdExpEstDirty = true;
	audio::click(0.45f);
}

static void edResetAll() {
	edCommitTextEdit();
	edPushUndo();
	const bool keepHist = sEdParams.showHist;
	sEdParams = {};
	sEdParams.showHist = keepHist;
	sEdStrokes.clear();
	sEdSelIds.clear();
	sEdZoom = 1.0f;
	sEdPanX = sEdPanY = 0.0f;
	sEdBaseDirty = true;
	sEdMarkupDirty = true;
	sEdHistDirty = true;
	sEdLiveBaked = false;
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

// ---- Clean Geometric Sans-Serif Vector Font (ASCII 32..126, 0..6 x 0..10 grid) ----
// Each glyph string encodes polylines separated by ';'. Each vertex is two chars (x='0'..'9', y='0'..'9' where y=0 is cap top, y=8 is baseline, y=10 descender).
static const char* edSansGlyph(char ch, float* outAdv) {
	if ((unsigned char)ch < 32 || (unsigned char)ch > 126) { *outAdv = 4.0f; return ""; }
	switch (ch) {
		case ' ': *outAdv = 3.2f; return "";
		case '!': *outAdv = 2.4f; return "1015;1718";
		case '"': *outAdv = 3.6f; return "1012;3032";
		case '#': *outAdv = 5.4f; return "2018;4038;0252;0656";
		case '$': *outAdv = 5.2f; return "514010010314445557481807;2028";
		case '%': *outAdv = 6.0f; return "0860;0020220200;4666684846";
		case '&': *outAdv = 5.6f; return "581311203041321406183855";
		case '\'': *outAdv = 2.2f; return "1012";
		case '(': *outAdv = 3.0f; return "20121628";
		case ')': *outAdv = 3.0f; return "00121608";
		case '*': *outAdv = 4.4f; return "2125;0244;4204";
		case '+': *outAdv = 4.8f; return "2226;0444";
		case ',': *outAdv = 2.4f; return "171809";
		case '-': *outAdv = 4.2f; return "0434";
		case '.': *outAdv = 2.4f; return "1718";
		case '/': *outAdv = 3.8f; return "0830";
		case '0': *outAdv = 5.2f; return "103041473818070110";
		case '1': *outAdv = 4.0f; return "022028;0838";
		case '2': *outAdv = 5.0f; return "02103041430848";
		case '3': *outAdv = 5.0f; return "01103041433414;344547381807";
		case '4': *outAdv = 5.2f; return "38300545";
		case '5': *outAdv = 5.0f; return "400003334447381807";
		case '6': *outAdv = 5.2f; return "4130100107183847453404";
		case '7': *outAdv = 5.0f; return "004018";
		case '8': *outAdv = 5.2f; return "14030110304143341405071838474534";
		case '9': *outAdv = 5.2f; return "4414030110304147381807";
		case ':': *outAdv = 2.4f; return "1213;1718";
		case ';': *outAdv = 2.4f; return "1213;171809";
		case '<': *outAdv = 4.6f; return "410447";
		case '=': *outAdv = 4.8f; return "0343;0545";
		case '>': *outAdv = 4.6f; return "014407";
		case '?': *outAdv = 4.8f; return "02103041432425;2728";
		case '@': *outAdv = 6.0f; return "4536261513223243455552401002061848";
		case 'A': *outAdv = 5.6f; return "08203058;1545";
		case 'B': *outAdv = 5.4f; return "08003041433404;3445473808";
		case 'C': *outAdv = 5.4f; return "5140100107184857";
		case 'D': *outAdv = 5.4f; return "08003041473808";
		case 'E': *outAdv = 4.8f; return "40000848;0434";
		case 'F': *outAdv = 4.6f; return "400008;0434";
		case 'G': *outAdv = 5.6f; return "51401001071848575434";
		case 'H': *outAdv = 5.4f; return "0008;4048;0444";
		case 'I': *outAdv = 2.8f; return "1018;0020;0828";
		case 'J': *outAdv = 4.8f; return "404638180706";
		case 'K': *outAdv = 5.2f; return "0008;4005;1448";
		case 'L': *outAdv = 4.6f; return "000848";
		case 'M': *outAdv = 6.4f; return "0800356068";
		case 'N': *outAdv = 5.6f; return "08005850";
		case 'O': *outAdv = 5.8f; return "104051574818070110";
		case 'P': *outAdv = 5.2f; return "08003041433404";
		case 'Q': *outAdv = 5.8f; return "104051574818070110;3658";
		case 'R': *outAdv = 5.4f; return "08003041433404;2448";
		case 'S': *outAdv = 5.2f; return "413010010314344547381807";
		case 'T': *outAdv = 5.2f; return "0040;2028";
		case 'U': *outAdv = 5.4f; return "000618384640";
		case 'V': *outAdv = 5.4f; return "002850";
		case 'W': *outAdv = 6.8f; return "0018335860";
		case 'X': *outAdv = 5.2f; return "0048;4008";
		case 'Y': *outAdv = 5.2f; return "002440;2428";
		case 'Z': *outAdv = 5.0f; return "00400848";
		case '[': *outAdv = 3.2f; return "20000828";
		case '\\': *outAdv = 3.8f; return "0038";
		case ']': *outAdv = 3.2f; return "00202808";
		case '^': *outAdv = 4.6f; return "032043";
		case '_': *outAdv = 4.8f; return "0848";
		case '`': *outAdv = 2.8f; return "0022";
		case 'a': *outAdv = 4.8f; return "0413334448;45150607183847";
		case 'b': *outAdv = 4.8f; return "0008;0413334447381807";
		case 'c': *outAdv = 4.6f; return "4433130407183847";
		case 'd': *outAdv = 4.8f; return "4048;4433130407183847";
		case 'e': *outAdv = 4.8f; return "05454433130407183847";
		case 'f': *outAdv = 3.4f; return "30201118;0333";
		case 'g': *outAdv = 4.8f; return "4348391908;4433130406173746";
		case 'h': *outAdv = 4.8f; return "0008;0413334448";
		case 'i': *outAdv = 2.4f; return "1011;1318";
		case 'j': *outAdv = 2.6f; return "2021;23281909";
		case 'k': *outAdv = 4.6f; return "0008;4306;1548";
		case 'l': *outAdv = 2.4f; return "101728";
		case 'm': *outAdv = 6.4f; return "0308;0413233438;3443536468";
		case 'n': *outAdv = 4.8f; return "0308;0413334448";
		case 'o': *outAdv = 5.0f; return "133344473818070413";
		case 'p': *outAdv = 4.8f; return "0309;0413334447381807";
		case 'q': *outAdv = 4.8f; return "4349;4433130407183847";
		case 'r': *outAdv = 3.6f; return "0308;051333";
		case 's': *outAdv = 4.4f; return "443313040515364647381807";
		case 't': *outAdv = 3.4f; return "11172838;0333";
		case 'u': *outAdv = 4.8f; return "030718384743";
		case 'v': *outAdv = 4.6f; return "032843";
		case 'w': *outAdv = 6.0f; return "0318354863";
		case 'x': *outAdv = 4.6f; return "0348;4308";
		case 'y': *outAdv = 4.6f; return "0327;431909";
		case 'z': *outAdv = 4.4f; return "03430848";
		case '{': *outAdv = 3.6f; return "302011130415172838";
		case '|': *outAdv = 2.4f; return "1019";
		case '}': *outAdv = 3.6f; return "001021233425271808";
		case '~': *outAdv = 4.8f; return "0413233443";
		default: *outAdv = 4.0f; return "";
	}
}

static void edSansGlyphMetrics(char ch, const char** outPoly, float* outMinX, float* outAdv) {
	if (ch == ' ') {
		if (outPoly) *outPoly = "";
		if (outMinX) *outMinX = 0.0f;
		if (outAdv) *outAdv = 4.5f;
		return;
	}
	float rawAdv = 0.0f;
	const char* poly = edSansGlyph(ch, &rawAdv);
	if (!poly || !poly[0]) {
		if (outPoly) *outPoly = "";
		if (outMinX) *outMinX = 0.0f;
		if (outAdv) *outAdv = fmaxf(3.0f, rawAdv);
		return;
	}
	float mnX = 99.0f, mxX = -99.0f;
	const char* p = poly;
	while (*p) {
		while (*p && *p != ';') {
			const float gx = (float)(p[0] - '0');
			if (gx < mnX) mnX = gx;
			if (gx > mxX) mxX = gx;
			p += (p[1] ? 2 : 1);
		}
		if (*p == ';') p++;
	}
	if (mnX > mxX) { mnX = 0.0f; mxX = 0.0f; }
	if (outPoly) *outPoly = poly;
	if (outMinX) *outMinX = mnX;
	// 0.95 grid-unit left bearing + (2.55 - 0.96 = 1.59) open whitespace gap between rounded strokes.
	if (outAdv) *outAdv = fmaxf(3.0f, (mxX - mnX) + 2.55f);
}

static void edMeasureSansText(const char* s, float pxH, float* outW, float* outH) {
	if (!s || !s[0]) { *outW = 0.0f; *outH = pxH; return; }
	const float k = pxH / 8.0f;
	float w = 0.0f;
	for (; *s; s++) {
		float adv = 0.0f;
		edSansGlyphMetrics(*s, nullptr, nullptr, &adv);
		w += adv * k;
	}
	*outW = w;
	*outH = pxH;
}

static float edSansOffsetX(const char* s, float pxH, int charIdx) {
	if (!s || !s[0]) return 0.0f;
	float rawW = 0.0f, rawH = pxH;
	edMeasureSansText(s, pxH, &rawW, &rawH);
	const float k = pxH / 8.0f;
	float pen = -rawW * 0.5f;
	for (int i = 0; s[i] && i < charIdx; i++) {
		float adv = 0.0f;
		edSansGlyphMetrics(s[i], nullptr, nullptr, &adv);
		pen += adv * k;
	}
	return pen;
}

static int edSansCharIndexAtX(const char* s, float pxH, float localX) {
	if (!s || !s[0]) return 0;
	float rawW = 0.0f, rawH = pxH;
	edMeasureSansText(s, pxH, &rawW, &rawH);
	const float k = pxH / 8.0f;
	float pen = -rawW * 0.5f;
	int idx = 0;
	for (; s[idx]; idx++) {
		float adv = 0.0f;
		edSansGlyphMetrics(s[idx], nullptr, nullptr, &adv);
		const float cw = adv * k;
		if (localX < pen + cw * 0.5f) return idx;
		pen += cw;
	}
	return idx;
}

static void edDrawDisc(uint8_t* layer, int w, int h, float cx, float cy, float rad, uint8_t cr, uint8_t cg, uint8_t cb, uint8_t ca, bool erase, int* bx0 = nullptr, int* by0 = nullptr, int* bx1 = nullptr, int* by1 = nullptr);
static void edDrawSeg(uint8_t* layer, int w, int h, float x0, float y0, float x1, float y1, float rad, uint8_t cr, uint8_t cg, uint8_t cb, uint8_t ca, bool erase, int* bx0 = nullptr, int* by0 = nullptr, int* bx1 = nullptr, int* by1 = nullptr);

static void edRenderSansText(uint8_t* layer, int w, int h, const char* s, float cx, float cy, float pxH,
                             float scaleX, float scaleY, float rot, uint8_t cr, uint8_t cg, uint8_t cb,
                             int* bx0 = nullptr, int* by0 = nullptr, int* bx1 = nullptr, int* by1 = nullptr) {
	if (!s || !s[0]) return;
	float rawW = 0.0f, rawH = 0.0f;
	edMeasureSansText(s, pxH, &rawW, &rawH);
	const float k = pxH / 8.0f;
	const float strokeR = std::max(0.75f, pxH * 0.060f * (fabsf(scaleX) + fabsf(scaleY)) * 0.5f);
	const float cs = cosf(rot), sn = sinf(rot);
	auto xform = [&](float lx, float ly, float* ox, float* oy) {
		const float sx = lx * scaleX, sy = ly * scaleY;
		*ox = cx + sx * cs - sy * sn;
		*oy = cy + sx * sn + sy * cs;
	};
	float penX = -rawW * 0.5f;
	const float baseTopY = -rawH * 0.5f;
	for (; *s; s++) {
		const char* poly = "";
		float minX = 0.0f, adv = 0.0f;
		edSansGlyphMetrics(*s, &poly, &minX, &adv);
		const float xShift = penX + (0.95f - minX) * k;
		const char* p = poly;
		while (*p) {
			int px0 = -1, py0 = -1;
			while (*p && *p != ';') {
				const int gx = p[0] - '0';
				const int gy = p[1] - '0';
				p += (p[1] ? 2 : 1);
				if (px0 >= 0) {
					float x0, y0, x1, y1;
					xform(xShift + px0 * k, baseTopY + py0 * k, &x0, &y0);
					xform(xShift + gx * k, baseTopY + gy * k, &x1, &y1);
					edDrawSeg(layer, w, h, x0, y0, x1, y1, strokeR, cr, cg, cb, 255, false, bx0, by0, bx1, by1);
				} else if (!*p || *p == ';') {
					float x0, y0;
					xform(xShift + gx * k, baseTopY + gy * k, &x0, &y0);
					edDrawDisc(layer, w, h, x0, y0, strokeR, cr, cg, cb, 255, false, bx0, by0, bx1, by1);
				}
				px0 = gx; py0 = gy;
			}
			if (*p == ';') p++;
		}
		penX += adv * k;
	}
}

// ---- Markup Geometry & Transform Helpers (pixel space so rotation/scale never skew) ----
static void edStrokeBaseCenter(const MarkupStroke& st, int w, int h, float* ocx, float* ocy) {
	if (st.pts.empty()) { *ocx = 0.0f; *ocy = 0.0f; return; }
	float mnX = st.pts[0].u * w, mxX = mnX;
	float mnY = st.pts[0].v * h, mxY = mnY;
	if (st.kind == MK_TEXT) { *ocx = mnX; *ocy = mnY; return; }
	for (const auto& pt : st.pts) {
		const float px = pt.u * w, py = pt.v * h;
		if (px < mnX) mnX = px; if (px > mxX) mxX = px;
		if (py < mnY) mnY = py; if (py > mxY) mxY = py;
	}
	*ocx = (mnX + mxX) * 0.5f;
	*ocy = (mnY + mxY) * 0.5f;
}

static void edTransformStrokePt(const MarkupStroke& st, int w, int h, float px, float py, float* ox, float* oy) {
	float bcx, bcy;
	edStrokeBaseCenter(st, w, h, &bcx, &bcy);
	const float lx = (px - bcx) * st.scaleX;
	const float ly = (py - bcy) * st.scaleY;
	const float cs = cosf(st.rot), sn = sinf(st.rot);
	*ox = bcx + st.offU * w + (lx * cs - ly * sn);
	*oy = bcy + st.offV * h + (lx * sn + ly * cs);
}

static float edStrokePixelRad(const MarkupStroke& st, int w) {
	const float scale = (float)w / 1000.0f;
	const float avgS = (fabsf(st.scaleX) + fabsf(st.scaleY)) * 0.5f;
	return std::max(1.0f, st.size * (st.kind == MK_HIGHLIGHT ? 1.85f : 0.6f) * scale * avgS);
}

static float edPointSegDist(float px, float py, float x0, float y0, float x1, float y1) {
	const float dx = x1 - x0, dy = y1 - y0;
	const float len2 = dx * dx + dy * dy;
	const float t = len2 > 1e-4f ? clampf(((px - x0) * dx + (py - y0) * dy) / len2, 0.0f, 1.0f) : 0.0f;
	const float qx = x0 + dx * t - px, qy = y0 + dy * t - py;
	return sqrtf(qx * qx + qy * qy);
}

static float edSegSegDist(float ax0, float ay0, float ax1, float ay1, float bx0, float by0, float bx1, float by1) {
	float d = fminf(fminf(edPointSegDist(ax0, ay0, bx0, by0, bx1, by1),
	                      edPointSegDist(ax1, ay1, bx0, by0, bx1, by1)),
	                fminf(edPointSegDist(bx0, by0, ax0, ay0, ax1, ay1),
	                      edPointSegDist(bx1, by1, ax0, ay0, ax1, ay1)));
	// Check proper intersection
	const float dax = ax1 - ax0, day = ay1 - ay0;
	const float dbx = bx1 - bx0, dby = by1 - by0;
	const float denom = dax * dby - day * dbx;
	if (fabsf(denom) > 1e-5f) {
		const float t = ((bx0 - ax0) * dby - (by0 - ay0) * dbx) / denom;
		const float u = ((bx0 - ax0) * day - (by0 - ay0) * dax) / denom;
		if (t >= 0.0f && t <= 1.0f && u >= 0.0f && u <= 1.0f) return 0.0f;
	}
	return d;
}

static void edStrokeAABB(const MarkupStroke& st, int w, int h, float* mnX, float* mnY, float* mxX, float* mxY) {
	if (st.pts.empty()) { *mnX = *mnY = *mxX = *mxY = 0.0f; return; }
	if (st.kind == MK_TEXT) {
		const float pxH = fmaxf(10.0f, st.size * 1.4f * ((float)w / 1000.0f));
		float tw = 0.0f, th = pxH;
		edMeasureSansText(st.text.empty() ? " " : st.text.c_str(), pxH, &tw, &th);
		const float hw = fmaxf(10.0f, tw * 0.5f * fabsf(st.scaleX)) + 4.0f;
		const float hh = fmaxf(8.0f, th * 0.5f * fabsf(st.scaleY)) + 4.0f;
		const float cx = st.pts[0].u * w + st.offU * w;
		const float cy = st.pts[0].v * h + st.offV * h;
		const float cs = fabsf(cosf(st.rot)), sn = fabsf(sinf(st.rot));
		const float ex = hw * cs + hh * sn, ey = hw * sn + hh * cs;
		*mnX = cx - ex; *mxX = cx + ex; *mnY = cy - ey; *mxY = cy + ey;
		return;
	}
	const float rad = edStrokePixelRad(st, w);
	float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
	auto addPt = [&](float tx, float ty) {
		if (tx < x0) x0 = tx; if (tx > x1) x1 = tx;
		if (ty < y0) y0 = ty; if (ty > y1) y1 = ty;
	};
	if (st.kind == MK_BOX && st.pts.size() >= 2) {
		const float u0 = st.pts.front().u * w, v0 = st.pts.front().v * h;
		const float u1 = st.pts.back().u * w, v1 = st.pts.back().v * h;
		float tx, ty;
		edTransformStrokePt(st, w, h, u0, v0, &tx, &ty); addPt(tx, ty);
		edTransformStrokePt(st, w, h, u1, v0, &tx, &ty); addPt(tx, ty);
		edTransformStrokePt(st, w, h, u1, v1, &tx, &ty); addPt(tx, ty);
		edTransformStrokePt(st, w, h, u0, v1, &tx, &ty); addPt(tx, ty);
	} else if (st.kind == MK_ARROW && st.pts.size() >= 2) {
		float ax0, ay0, ax1, ay1;
		edTransformStrokePt(st, w, h, st.pts.front().u * w, st.pts.front().v * h, &ax0, &ay0);
		edTransformStrokePt(st, w, h, st.pts.back().u * w, st.pts.back().v * h, &ax1, &ay1);
		addPt(ax0, ay0);
		addPt(ax1, ay1);
		const float ang = atan2f(ay1 - ay0, ax1 - ax0);
		const float head = std::max(10.0f, rad * 4.5f);
		addPt(ax1 - cosf(ang - 0.5f) * head, ay1 - sinf(ang - 0.5f) * head);
		addPt(ax1 - cosf(ang + 0.5f) * head, ay1 - sinf(ang + 0.5f) * head);
	} else {
		for (const auto& pt : st.pts) {
			float tx, ty;
			edTransformStrokePt(st, w, h, pt.u * w, pt.v * h, &tx, &ty);
			addPt(tx, ty);
		}
	}
	*mnX = x0 - rad; *mnY = y0 - rad; *mxX = x1 + rad; *mxY = y1 + rad;
}

static bool edStrokeHit(const MarkupStroke& st, int w, int h, float px, float py, float extraPad) {
	if (st.kind == MK_ERASER || st.pts.empty()) return false;
	if (st.kind == MK_TEXT) {
		const float pxH = fmaxf(10.0f, st.size * 1.4f * ((float)w / 1000.0f));
		float tw = 0.0f, th = pxH;
		edMeasureSansText(st.text.empty() ? " " : st.text.c_str(), pxH, &tw, &th);
		const float cx = st.pts[0].u * w + st.offU * w;
		const float cy = st.pts[0].v * h + st.offV * h;
		const float dx = px - cx, dy = py - cy;
		const float cs = cosf(-st.rot), sn = sinf(-st.rot);
		const float lx = dx * cs - dy * sn;
		const float ly = dx * sn + dy * cs;
		const float hw = fmaxf(12.0f, tw * 0.5f * fabsf(st.scaleX)) + extraPad;
		const float hh = fmaxf(10.0f, th * 0.5f * fabsf(st.scaleY)) + extraPad;
		return fabsf(lx) <= hw && fabsf(ly) <= hh;
	}
	const float rad = edStrokePixelRad(st, w) + extraPad;
	if (st.pts.size() == 1) {
		float tx, ty;
		edTransformStrokePt(st, w, h, st.pts[0].u * w, st.pts[0].v * h, &tx, &ty);
		return hypotf(px - tx, py - ty) <= rad;
	}
	if (st.kind == MK_BOX && st.pts.size() >= 2) {
		float x0, y0, x1, y1, x2, y2, x3, y3;
		const float u0 = st.pts.front().u * w, v0 = st.pts.front().v * h;
		const float u1 = st.pts.back().u * w, v1 = st.pts.back().v * h;
		edTransformStrokePt(st, w, h, u0, v0, &x0, &y0);
		edTransformStrokePt(st, w, h, u1, v0, &x1, &y1);
		edTransformStrokePt(st, w, h, u1, v1, &x2, &y2);
		edTransformStrokePt(st, w, h, u0, v1, &x3, &y3);
		return edPointSegDist(px, py, x0, y0, x1, y1) <= rad ||
		       edPointSegDist(px, py, x1, y1, x2, y2) <= rad ||
		       edPointSegDist(px, py, x2, y2, x3, y3) <= rad ||
		       edPointSegDist(px, py, x3, y3, x0, y0) <= rad;
	}
	for (size_t i = 1; i < st.pts.size(); i++) {
		float x0, y0, x1, y1;
		edTransformStrokePt(st, w, h, st.pts[i - 1].u * w, st.pts[i - 1].v * h, &x0, &y0);
		edTransformStrokePt(st, w, h, st.pts[i].u * w, st.pts[i].v * h, &x1, &y1);
		if (edPointSegDist(px, py, x0, y0, x1, y1) <= rad) return true;
	}
	return false;
}

static bool edBrushStrokesConnected(const MarkupStroke& a, const MarkupStroke& b, int w, int h) {
	if ((a.kind != MK_PENCIL && a.kind != MK_HIGHLIGHT) || (b.kind != MK_PENCIL && b.kind != MK_HIGHLIGHT)) return false;
	if (a.pts.empty() || b.pts.empty()) return false;
	float ax0, ay0, ax1, ay1, bx0, by0, bx1, by1;
	edStrokeAABB(a, w, h, &ax0, &ay0, &ax1, &ay1);
	edStrokeAABB(b, w, h, &bx0, &by0, &bx1, &by1);
	if (ax1 + 4.0f < bx0 || bx1 + 4.0f < ax0 || ay1 + 4.0f < by0 || by1 + 4.0f < ay0) return false;
	const float thresh = edStrokePixelRad(a, w) + edStrokePixelRad(b, w) + 4.0f;
	const size_t sa = a.pts.size(), sb = b.pts.size();
	const size_t stepA = sa > 40 ? sa / 28 : 1;
	const size_t stepB = sb > 40 ? sb / 28 : 1;
	for (size_t i = 0; i < sa; i += stepA) {
		const size_t i2 = std::min(sa - 1, i + stepA);
		float px0, py0, px1, py1;
		edTransformStrokePt(a, w, h, a.pts[i].u * w, a.pts[i].v * h, &px0, &py0);
		edTransformStrokePt(a, w, h, a.pts[i2].u * w, a.pts[i2].v * h, &px1, &py1);
		for (size_t j = 0; j < sb; j += stepB) {
			const size_t j2 = std::min(sb - 1, j + stepB);
			float qx0, qy0, qx1, qy1;
			edTransformStrokePt(b, w, h, b.pts[j].u * w, b.pts[j].v * h, &qx0, &qy0);
			edTransformStrokePt(b, w, h, b.pts[j2].u * w, b.pts[j2].v * h, &qx1, &qy1);
			if (edSegSegDist(px0, py0, px1, py1, qx0, qy0, qx1, qy1) <= thresh) return true;
		}
	}
	return false;
}

static void edCollectConnectedGroup(int seedIdx, int w, int h, std::vector<int>* outIds) {
	outIds->clear();
	if (seedIdx < 0 || seedIdx >= (int)sEdStrokes.size()) return;
	const MarkupStroke& seed = sEdStrokes[seedIdx];
	if (seed.kind != MK_PENCIL && seed.kind != MK_HIGHLIGHT) {
		outIds->push_back(seedIdx);
		return;
	}
	std::vector<uint8_t> vis(sEdStrokes.size(), 0);
	std::vector<int> q;
	vis[seedIdx] = 1;
	q.push_back(seedIdx);
	for (size_t qi = 0; qi < q.size(); qi++) {
		const int cur = q[qi];
		outIds->push_back(cur);
		for (int j = 0; j < (int)sEdStrokes.size(); j++) {
			if (vis[j]) continue;
			if (edBrushStrokesConnected(sEdStrokes[cur], sEdStrokes[j], w, h)) {
				vis[j] = 1;
				q.push_back(j);
			}
		}
	}
}

static void edRecomputeSelGroup(int w, int h) {
	if (sEdSelIds.empty()) { sEdSelHW = sEdSelHH = sEdSelRot = 0.0f; return; }
	// Keep valid indices only
	std::vector<int> valid;
	for (int id : sEdSelIds)
		if (id >= 0 && id < (int)sEdStrokes.size() && sEdStrokes[id].kind != MK_ERASER) valid.push_back(id);
	sEdSelIds = valid;
	if (sEdSelIds.empty()) { sEdSelHW = sEdSelHH = sEdSelRot = 0.0f; return; }
	if (sEdSelIds.size() == 1 && sEdStrokes[sEdSelIds[0]].kind == MK_TEXT) {
		const auto& st = sEdStrokes[sEdSelIds[0]];
		const float pxH = fmaxf(10.0f, st.size * 1.4f * ((float)w / 1000.0f));
		float tw = 0.0f, th = pxH;
		edMeasureSansText(st.text.empty() ? " " : st.text.c_str(), pxH, &tw, &th);
		sEdSelPivotX = st.pts[0].u * w + st.offU * w;
		sEdSelPivotY = st.pts[0].v * h + st.offV * h;
		sEdSelHW = fmaxf(12.0f, tw * 0.5f * fabsf(st.scaleX)) + 5.0f;
		sEdSelHH = fmaxf(10.0f, th * 0.5f * fabsf(st.scaleY)) + 5.0f;
		sEdSelRot = st.rot;
		return;
	}
	float mnX = 1e9f, mnY = 1e9f, mxX = -1e9f, mxY = -1e9f;
	for (int id : sEdSelIds) {
		float a, b, c, d;
		edStrokeAABB(sEdStrokes[id], w, h, &a, &b, &c, &d);
		mnX = fminf(mnX, a); mnY = fminf(mnY, b);
		mxX = fmaxf(mxX, c); mxY = fmaxf(mxY, d);
	}
	sEdSelPivotX = (mnX + mxX) * 0.5f;
	sEdSelPivotY = (mnY + mxY) * 0.5f;
	sEdSelHW = fmaxf(10.0f, (mxX - mnX) * 0.5f);
	sEdSelHH = fmaxf(10.0f, (mxY - mnY) * 0.5f);
	sEdSelRot = (sEdSelIds.size() == 1) ? sEdStrokes[sEdSelIds[0]].rot : 0.0f;
}

static inline void edExpandBox(int* bx0, int* by0, int* bx1, int* by1, int x0, int y0, int x1, int y1) {
	if (bx0 && x0 < *bx0) *bx0 = x0;
	if (by0 && y0 < *by0) *by0 = y0;
	if (bx1 && x1 > *bx1) *bx1 = x1;
	if (by1 && y1 > *by1) *by1 = y1;
}

// Separate transparent RGBA markup layer so erasing never damages the screenshot underneath.
static void edDrawDisc(uint8_t* layer, int w, int h, float cx, float cy, float rad, uint8_t cr, uint8_t cg, uint8_t cb, uint8_t ca, bool erase, int* bx0, int* by0, int* bx1, int* by1) {
	const int x0 = std::max(0, (int)floorf(cx - rad));
	const int x1 = std::min(w - 1, (int)ceilf(cx + rad));
	const int y0 = std::max(0, (int)floorf(cy - rad));
	const int y1 = std::min(h - 1, (int)ceilf(cy + rad));
	if (x0 > x1 || y0 > y1) return;
	edExpandBox(bx0, by0, bx1, by1, x0, y0, x1, y1);
	const float r2 = rad * rad;
	if (ca == 255 && !erase) {
		for (int y = y0; y <= y1; y++) {
			const float dy2 = (y - cy) * (y - cy);
			uint8_t* row = layer + ((size_t)y * w + x0) * 4;
			for (int x = x0; x <= x1; x++, row += 4) {
				const float dx = x - cx;
				if (dx * dx + dy2 <= r2) {
					row[0] = cr; row[1] = cg; row[2] = cb; row[3] = 255;
				}
			}
		}
		return;
	}
	const float sa = ca / 255.0f;
	for (int y = y0; y <= y1; y++) {
		const float dy2 = (y - cy) * (y - cy);
		uint8_t* p = layer + ((size_t)y * w + x0) * 4;
		for (int x = x0; x <= x1; x++, p += 4) {
			const float dx = x - cx;
			if (dx * dx + dy2 > r2) continue;
			if (erase) {
				p[0] = p[1] = p[2] = p[3] = 0;
			} else {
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

// Analytical point-to-segment capsule rasterizer over tight bbox (zero overlapping disc stamping!).
static void edDrawSeg(uint8_t* layer, int w, int h, float x0f, float y0f, float x1f, float y1f, float rad, uint8_t cr, uint8_t cg, uint8_t cb, uint8_t ca, bool erase, int* bx0, int* by0, int* bx1, int* by1) {
	const int x0 = std::max(0, (int)floorf(fminf(x0f, x1f) - rad - 1.0f));
	const int x1 = std::min(w - 1, (int)ceilf(fmaxf(x0f, x1f) + rad + 1.0f));
	const int y0 = std::max(0, (int)floorf(fminf(y0f, y1f) - rad - 1.0f));
	const int y1 = std::min(h - 1, (int)ceilf(fmaxf(y0f, y1f) + rad + 1.0f));
	if (x0 > x1 || y0 > y1) return;
	edExpandBox(bx0, by0, bx1, by1, x0, y0, x1, y1);
	const float dx = x1f - x0f, dy = y1f - y0f;
	const float len2 = dx * dx + dy * dy;
	const float invLen2 = len2 > 1e-4f ? (1.0f / len2) : 0.0f;
	const float r2 = rad * rad;
	if (ca == 255 && !erase) {
		for (int y = y0; y <= y1; y++) {
			const float py = (float)y - y0f;
			uint8_t* p = layer + ((size_t)y * w + x0) * 4;
			for (int x = x0; x <= x1; x++, p += 4) {
				const float px = (float)x - x0f;
				float t = (px * dx + py * dy) * invLen2;
				if (t < 0.0f) t = 0.0f;
				else if (t > 1.0f) t = 1.0f;
				const float qx = px - dx * t;
				const float qy = py - dy * t;
				if (qx * qx + qy * qy <= r2) {
					p[0] = cr; p[1] = cg; p[2] = cb; p[3] = 255;
				}
			}
		}
		return;
	}
	const float sa = ca / 255.0f;
	for (int y = y0; y <= y1; y++) {
		const float py = (float)y - y0f;
		uint8_t* p = layer + ((size_t)y * w + x0) * 4;
		for (int x = x0; x <= x1; x++, p += 4) {
			const float px = (float)x - x0f;
			float t = (px * dx + py * dy) * invLen2;
			if (t < 0.0f) t = 0.0f;
			else if (t > 1.0f) t = 1.0f;
			const float qx = px - dx * t;
			const float qy = py - dy * t;
			if (qx * qx + qy * qy > r2) continue;
			if (erase) {
				p[0] = p[1] = p[2] = p[3] = 0;
			} else {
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

static void edRasterMaskDisc(uint8_t* mask, int w, int h, float cx, float cy, float rad, int* bx0 = nullptr, int* by0 = nullptr, int* bx1 = nullptr, int* by1 = nullptr) {
	const int x0 = std::max(0, (int)floorf(cx - rad));
	const int x1 = std::min(w - 1, (int)ceilf(cx + rad));
	const int y0 = std::max(0, (int)floorf(cy - rad));
	const int y1 = std::min(h - 1, (int)ceilf(cy + rad));
	if (x0 > x1 || y0 > y1) return;
	edExpandBox(bx0, by0, bx1, by1, x0, y0, x1, y1);
	const float r2 = rad * rad;
	for (int y = y0; y <= y1; y++) {
		const float dy2 = (y - cy) * (y - cy);
		uint8_t* row = mask + (size_t)y * w;
		for (int x = x0; x <= x1; x++) {
			const float dx = x - cx;
			if (dx * dx + dy2 <= r2) row[x] = 255;
		}
	}
}

static void edRasterMaskCapsule(uint8_t* mask, int w, int h, float x0f, float y0f, float x1f, float y1f, float rad, int* bx0, int* by0, int* bx1, int* by1) {
	const int x0 = std::max(0, (int)floorf(fminf(x0f, x1f) - rad - 1.0f));
	const int x1 = std::min(w - 1, (int)ceilf(fmaxf(x0f, x1f) + rad + 1.0f));
	const int y0 = std::max(0, (int)floorf(fminf(y0f, y1f) - rad - 1.0f));
	const int y1 = std::min(h - 1, (int)ceilf(fmaxf(y0f, y1f) + rad + 1.0f));
	if (x0 > x1 || y0 > y1) return;
	edExpandBox(bx0, by0, bx1, by1, x0, y0, x1, y1);
	const float dx = x1f - x0f, dy = y1f - y0f;
	const float len2 = dx * dx + dy * dy;
	const float invLen2 = len2 > 1e-4f ? (1.0f / len2) : 0.0f;
	const float r2 = rad * rad;
	for (int y = y0; y <= y1; y++) {
		const float py = (float)y - y0f;
		uint8_t* row = mask + (size_t)y * w;
		for (int x = x0; x <= x1; x++) {
			const float px = (float)x - x0f;
			float t = (px * dx + py * dy) * invLen2;
			if (t < 0.0f) t = 0.0f;
			else if (t > 1.0f) t = 1.0f;
			const float qx = px - dx * t;
			const float qy = py - dy * t;
			if (qx * qx + qy * qy <= r2) row[x] = 255;
		}
	}
}

// Real carve/split Eraser: bakes freehand strokes and shapes (Box/Line/Arrow) into subdivided
// world-space polylines and drops segments within eraseRad so erased gaps move WITH the shape.
// Never modifies MK_TEXT boxes and never stores MK_ERASER mask strokes.
static void edSubdivideSeg(std::vector<MarkupPt>& out, float x0, float y0, float x1, float y1, float stepPx, int w, int h) {
	const float dist = hypotf(x1 - x0, y1 - y0);
	const int n = std::max(1, (int)ceilf(dist / fmaxf(2.0f, stepPx)));
	if (out.empty()) out.push_back({x0 / (float)w, y0 / (float)h});
	for (int i = 1; i <= n; i++) {
		const float t = (float)i / (float)n;
		out.push_back({(x0 + (x1 - x0) * t) / (float)w, (y0 + (y1 - y0) * t) / (float)h});
	}
}

static void edBakeStrokeToPolylines(const MarkupStroke& st, int w, int h, std::vector<std::vector<MarkupPt>>* outRuns, float stepPx = 4.0f) {
	outRuns->clear();
	if (st.pts.empty() || w <= 0 || h <= 0) return;
	stepPx = fmaxf(4.0f, stepPx);
	if (st.kind == MK_BOX && st.pts.size() >= 2) {
		float c[4][2];
		const float u0 = st.pts.front().u * w, v0 = st.pts.front().v * h;
		const float u1 = st.pts.back().u * w, v1 = st.pts.back().v * h;
		edTransformStrokePt(st, w, h, u0, v0, &c[0][0], &c[0][1]);
		edTransformStrokePt(st, w, h, u1, v0, &c[1][0], &c[1][1]);
		edTransformStrokePt(st, w, h, u1, v1, &c[2][0], &c[2][1]);
		edTransformStrokePt(st, w, h, u0, v1, &c[3][0], &c[3][1]);
		std::vector<MarkupPt> run;
		for (int e = 0; e < 4; e++) {
			const int ne = (e + 1) & 3;
			edSubdivideSeg(run, c[e][0], c[e][1], c[ne][0], c[ne][1], stepPx, w, h);
		}
		outRuns->push_back(std::move(run));
	} else if (st.kind == MK_LINE && st.pts.size() >= 2) {
		float x0, y0, x1, y1;
		edTransformStrokePt(st, w, h, st.pts.front().u * w, st.pts.front().v * h, &x0, &y0);
		edTransformStrokePt(st, w, h, st.pts.back().u * w, st.pts.back().v * h, &x1, &y1);
		std::vector<MarkupPt> run;
		edSubdivideSeg(run, x0, y0, x1, y1, stepPx, w, h);
		outRuns->push_back(std::move(run));
	} else if (st.kind == MK_ARROW && st.pts.size() >= 2) {
		float x0, y0, x1, y1;
		edTransformStrokePt(st, w, h, st.pts.front().u * w, st.pts.front().v * h, &x0, &y0);
		edTransformStrokePt(st, w, h, st.pts.back().u * w, st.pts.back().v * h, &x1, &y1);
		const float rad = edStrokePixelRad(st, w);
		const float ang = atan2f(y1 - y0, x1 - x0);
		const float head = std::max(10.0f, rad * 4.5f);
		std::vector<MarkupPt> shaft, lWing, rWing;
		edSubdivideSeg(shaft, x0, y0, x1, y1, stepPx, w, h);
		edSubdivideSeg(lWing, x1, y1, x1 - cosf(ang - 0.5f) * head, y1 - sinf(ang - 0.5f) * head, stepPx, w, h);
		edSubdivideSeg(rWing, x1, y1, x1 - cosf(ang + 0.5f) * head, y1 - sinf(ang + 0.5f) * head, stepPx, w, h);
		outRuns->push_back(std::move(shaft));
		outRuns->push_back(std::move(lWing));
		outRuns->push_back(std::move(rWing));
	} else {
		std::vector<MarkupPt> run;
		if (st.pts.size() == 1) {
			float x0, y0;
			edTransformStrokePt(st, w, h, st.pts[0].u * w, st.pts[0].v * h, &x0, &y0);
			run.push_back({x0 / (float)w, y0 / (float)h});
		} else {
			for (size_t i = 1; i < st.pts.size(); i++) {
				float x0, y0, x1, y1;
				edTransformStrokePt(st, w, h, st.pts[i - 1].u * w, st.pts[i - 1].v * h, &x0, &y0);
				edTransformStrokePt(st, w, h, st.pts[i].u * w, st.pts[i].v * h, &x1, &y1);
				edSubdivideSeg(run, x0, y0, x1, y1, stepPx, w, h);
			}
		}
		if (!run.empty()) outRuns->push_back(std::move(run));
	}
}

static bool edApplyEraserAt(float ppx, float ppy, float eraseRad, int w, int h) {
	if (sEdStrokes.empty() || w <= 0 || h <= 0) return false;
	bool anyHit = false;
	std::vector<MarkupStroke> next;
	next.reserve(sEdStrokes.size() + 4);
	std::vector<std::vector<MarkupPt>> runs;
	for (const auto& st : sEdStrokes) {
		if (st.kind == MK_ERASER) continue;  // never persist mask strokes
		if (st.kind == MK_TEXT || st.pts.empty()) {
			next.push_back(st);
			continue;
		}
		float ax0, ay0, ax1, ay1;
		edStrokeAABB(st, w, h, &ax0, &ay0, &ax1, &ay1);
		if (ax1 + eraseRad < ppx || ax0 - eraseRad > ppx || ay1 + eraseRad < ppy || ay0 - eraseRad > ppy) {
			next.push_back(st);
			continue;
		}
		const float sRad = edStrokePixelRad(st, w);
		if (!edStrokeHit(st, w, h, ppx, ppy, eraseRad)) {
			next.push_back(st);
			continue;
		}
		// Hit! Carve and split into real surviving polyline pieces.
		if (sEdEraseUndoPending) {
			edPushUndo();
			sEdEraseUndoPending = false;
		}
		anyHit = true;
		edBakeStrokeToPolylines(st, w, h, &runs, fmaxf(4.0f, eraseRad * 0.45f));
		const int outKind = (st.kind == MK_HIGHLIGHT) ? MK_HIGHLIGHT : MK_PENCIL;
		const float hitThresh = eraseRad + sRad * 0.35f;
		const bool singleDotOrig = (st.pts.size() == 1 && (st.kind == MK_PENCIL || st.kind == MK_HIGHLIGHT));
		for (const auto& poly : runs) {
			if (poly.size() == 1 && singleDotOrig) {
				if (hypotf(poly[0].u * w - ppx, poly[0].v * h - ppy) > hitThresh) {
					MarkupStroke piece;
					piece.kind = outKind;
					piece.colorIdx = st.colorIdx;
					piece.size = st.size;
					piece.pts = poly;
					next.push_back(std::move(piece));
				}
				continue;
			}
			std::vector<MarkupPt> cur;
			for (size_t i = 0; i < poly.size(); i++) {
				const float d = hypotf(poly[i].u * w - ppx, poly[i].v * h - ppy);
				if (d > hitThresh) {
					cur.push_back(poly[i]);
				} else {
					if (cur.size() >= 2) {
						MarkupStroke piece;
						piece.kind = outKind;
						piece.colorIdx = st.colorIdx;
						piece.size = st.size;
						piece.pts = std::move(cur);
						next.push_back(std::move(piece));
					}
					cur.clear();
				}
			}
			if (cur.size() >= 2) {
				MarkupStroke piece;
				piece.kind = outKind;
				piece.colorIdx = st.colorIdx;
				piece.size = st.size;
				piece.pts = std::move(cur);
				next.push_back(std::move(piece));
			}
		}
	}
	if (anyHit) {
		sEdStrokes = std::move(next);
		sEdSelIds.clear();
		sEdMarkupDirty = true;
		sEdExpEstDirty = true;
	}
	return anyHit;
}

static bool edApplyEraserSeg(float x0, float y0, float x1, float y1, float eraseRad, int w, int h) {
	const float dist = hypotf(x1 - x0, y1 - y0);
	const int steps = std::max(1, (int)ceilf(dist / fmaxf(2.0f, eraseRad * 0.45f)));
	bool hit = false;
	for (int i = 0; i <= steps; i++) {
		const float t = (float)i / (float)steps;
		if (edApplyEraserAt(x0 + (x1 - x0) * t, y0 + (y1 - y0) * t, eraseRad, w, h)) hit = true;
	}
	return hit;
}

static void edRasterizeStrokesToLayer(uint8_t* layer, int w, int h, const std::vector<MarkupStroke>& strokes,
                                      const std::vector<uint8_t>* skipMask, int* ox0, int* oy0, int* ox1, int* oy1) {
	int bx0 = w, by0 = h, bx1 = -1, by1 = -1;
	const size_t hlNeed = (size_t)w * (size_t)h;
	const float scale = (float)w / 1000.0f;
	for (size_t idx = 0; idx < strokes.size(); idx++) {
		if (skipMask && idx < skipMask->size() && (*skipMask)[idx]) continue;
		const auto& st = strokes[idx];
		if (st.pts.empty()) continue;
		const u32 c = kMarkupColors[st.colorIdx & 3];
		const uint8_t cr = (uint8_t)(c & 255);
		const uint8_t cg = (uint8_t)((c >> 8) & 255);
		const uint8_t cb = (uint8_t)((c >> 16) & 255);
		const bool erase = (st.kind == MK_ERASER);
		const float rad = edStrokePixelRad(st, w);
		if (st.kind == MK_TEXT) {
			if (st.text.empty()) continue;
			const float pxH = fmaxf(10.0f, st.size * 1.4f * scale);
			const float tcx = st.pts[0].u * w + st.offU * w;
			const float tcy = st.pts[0].v * h + st.offV * h;
			edRenderSansText(layer, w, h, st.text.c_str(), tcx, tcy, pxH, st.scaleX, st.scaleY, st.rot, cr, cg, cb, &bx0, &by0, &bx1, &by1);
		} else if (st.kind == MK_HIGHLIGHT) {
			// True translucent highlighter: single coverage mask scoped strictly to the stroke's bbox!
			if (sEdHlMask.size() < hlNeed) sEdHlMask.assign(hlNeed, 0);
			int hx0 = w, hy0 = h, hx1 = -1, hy1 = -1;
			if (st.pts.size() == 1) {
				float x0, y0;
				edTransformStrokePt(st, w, h, st.pts[0].u * w, st.pts[0].v * h, &x0, &y0);
				edRasterMaskDisc(sEdHlMask.data(), w, h, x0, y0, rad, &hx0, &hy0, &hx1, &hy1);
			} else {
				for (size_t i = 1; i < st.pts.size(); i++) {
					float x0, y0, x1, y1;
					edTransformStrokePt(st, w, h, st.pts[i - 1].u * w, st.pts[i - 1].v * h, &x0, &y0);
					edTransformStrokePt(st, w, h, st.pts[i].u * w, st.pts[i].v * h, &x1, &y1);
					edRasterMaskCapsule(sEdHlMask.data(), w, h, x0, y0, x1, y1, rad, &hx0, &hy0, &hx1, &hy1);
				}
			}
			if (hx0 <= hx1 && hy0 <= hy1) {
				edExpandBox(&bx0, &by0, &bx1, &by1, hx0, hy0, hx1, hy1);
				const uint8_t ha = 92;  // ~36% translucent marker tint
				const float sa = ha / 255.0f;
				const float invSa = 1.0f - sa;
				for (int y = hy0; y <= hy1; y++) {
					uint8_t* mRow = sEdHlMask.data() + (size_t)y * w;
					uint8_t* lRow = layer + ((size_t)y * w) * 4;
					for (int x = hx0; x <= hx1; x++) {
						if (!mRow[x]) continue;
						mRow[x] = 0;  // clear in-place so next highlighter starts clean with zero full-buffer memset
						uint8_t* p = lRow + (size_t)x * 4;
						const float da = p[3] / 255.0f;
						const float oa = sa + da * invSa;
						if (oa > 0.001f) {
							p[0] = (uint8_t)((cr * sa + p[0] * da * invSa) / oa);
							p[1] = (uint8_t)((cg * sa + p[1] * da * invSa) / oa);
							p[2] = (uint8_t)((cb * sa + p[2] * da * invSa) / oa);
							p[3] = (uint8_t)(oa * 255.0f);
						}
					}
				}
			}
		} else if (st.kind == MK_PENCIL || st.kind == MK_ERASER) {
			if (st.pts.size() == 1) {
				float x0, y0;
				edTransformStrokePt(st, w, h, st.pts[0].u * w, st.pts[0].v * h, &x0, &y0);
				edDrawDisc(layer, w, h, x0, y0, rad, cr, cg, cb, 255, erase, &bx0, &by0, &bx1, &by1);
			} else {
				for (size_t i = 1; i < st.pts.size(); i++) {
					float x0, y0, x1, y1;
					edTransformStrokePt(st, w, h, st.pts[i - 1].u * w, st.pts[i - 1].v * h, &x0, &y0);
					edTransformStrokePt(st, w, h, st.pts[i].u * w, st.pts[i].v * h, &x1, &y1);
					edDrawSeg(layer, w, h, x0, y0, x1, y1, rad, cr, cg, cb, 255, erase, &bx0, &by0, &bx1, &by1);
				}
			}
		} else if (st.pts.size() >= 2) {
			float x0, y0, x1, y1;
			edTransformStrokePt(st, w, h, st.pts.front().u * w, st.pts.front().v * h, &x0, &y0);
			edTransformStrokePt(st, w, h, st.pts.back().u * w, st.pts.back().v * h, &x1, &y1);
			if (st.kind == MK_LINE) {
				edDrawSeg(layer, w, h, x0, y0, x1, y1, rad, cr, cg, cb, 255, false, &bx0, &by0, &bx1, &by1);
			} else if (st.kind == MK_ARROW) {
				edDrawSeg(layer, w, h, x0, y0, x1, y1, rad, cr, cg, cb, 255, false, &bx0, &by0, &bx1, &by1);
				const float ang = atan2f(y1 - y0, x1 - x0);
				const float head = std::max(10.0f, rad * 4.5f);
				edDrawSeg(layer, w, h, x1, y1, x1 - cosf(ang - 0.5f) * head, y1 - sinf(ang - 0.5f) * head, rad, cr, cg, cb, 255, false, &bx0, &by0, &bx1, &by1);
				edDrawSeg(layer, w, h, x1, y1, x1 - cosf(ang + 0.5f) * head, y1 - sinf(ang + 0.5f) * head, rad, cr, cg, cb, 255, false, &bx0, &by0, &bx1, &by1);
			} else if (st.kind == MK_BOX) {
				float c0x, c0y, c1x, c1y, c2x, c2y, c3x, c3y;
				const float u0 = st.pts.front().u * w, v0 = st.pts.front().v * h;
				const float u1 = st.pts.back().u * w, v1 = st.pts.back().v * h;
				edTransformStrokePt(st, w, h, u0, v0, &c0x, &c0y);
				edTransformStrokePt(st, w, h, u1, v0, &c1x, &c1y);
				edTransformStrokePt(st, w, h, u1, v1, &c2x, &c2y);
				edTransformStrokePt(st, w, h, u0, v1, &c3x, &c3y);
				edDrawSeg(layer, w, h, c0x, c0y, c1x, c1y, rad, cr, cg, cb, 255, false, &bx0, &by0, &bx1, &by1);
				edDrawSeg(layer, w, h, c1x, c1y, c2x, c2y, rad, cr, cg, cb, 255, false, &bx0, &by0, &bx1, &by1);
				edDrawSeg(layer, w, h, c2x, c2y, c3x, c3y, rad, cr, cg, cb, 255, false, &bx0, &by0, &bx1, &by1);
				edDrawSeg(layer, w, h, c3x, c3y, c0x, c0y, rad, cr, cg, cb, 255, false, &bx0, &by0, &bx1, &by1);
			}
		}
	}
	if (ox0) *ox0 = bx0;
	if (oy0) *oy0 = by0;
	if (ox1) *ox1 = bx1;
	if (oy1) *oy1 = by1;
}

static void edCompositeMarkup(photo_io::ImageRGBA16* img, const std::vector<MarkupStroke>& strokes) {
	if (!img || strokes.empty() || img->w <= 0 || img->h <= 0) return;
	const int w = img->w, h = img->h;
	std::vector<uint8_t> layer((size_t)w * (size_t)h * 4, 0);
	int mx0 = 0, my0 = 0, mx1 = -1, my1 = -1;
	edRasterizeStrokesToLayer(layer.data(), w, h, strokes, nullptr, &mx0, &my0, &mx1, &my1);
	if (mx0 > mx1 || my0 > my1) return;
	for (int y = my0; y <= my1; y++) {
		const uint8_t* lRow = layer.data() + ((size_t)y * w) * 4;
		uint16_t* dRow = img->px.data() + ((size_t)y * w) * 4;
		for (int x = mx0; x <= mx1; x++) {
			const uint8_t la = lRow[x * 4 + 3];
			if (!la) continue;
			const float sa = la / 255.0f;
			uint16_t* dst = dRow + x * 4;
			const float rSrc = lRow[x * 4 + 0] * 257.0f;
			const float gSrc = lRow[x * 4 + 1] * 257.0f;
			const float bSrc = lRow[x * 4 + 2] * 257.0f;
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

static void edCompositeStamp8(uint8_t* px, int w, int h) {
	if (!px || w < 64 || h < 32) return;
	const int bh = std::max(14, h / 24);
	const int bw = std::min(w - 8, bh * 6);
	const int x0 = w - bw - std::max(8, w / 60);
	const int y0 = h - bh - std::max(8, h / 60);
	for (int y = y0; y < y0 + bh; y++) {
		uint8_t* row = px + (size_t)y * w * 4;
		for (int x = x0; x < x0 + bw; x++) {
			uint8_t* p = row + x * 4;
			const bool border = (x == x0 || x == x0 + bw - 1 || y == y0 || y == y0 + bh - 1);
			if (border) {
				p[0] = (uint8_t)(255 * 0.65f + p[0] * 0.35f);
				p[1] = (uint8_t)(210 * 0.65f + p[1] * 0.35f);
				p[2] = (uint8_t)(109 * 0.65f + p[2] * 0.35f);
			} else {
				p[0] = (uint8_t)(p[0] * 0.55f);
				p[1] = (uint8_t)(p[1] * 0.55f);
				p[2] = (uint8_t)(p[2] * 0.55f);
			}
		}
	}
}

static bool edIsLiveOverlayActive() {
	return sEdDrawingStroke || (sEdSelDrag >= 1 && sEdSelDrag <= 11 && sEdSelDrag != 7) || sEdEditTextIdx >= 0;
}

static void edComputeHistogram() {
	const int w = sEdPrevW, h = sEdPrevH;
	if (w <= 0 || h <= 0 || sEdPreviewRGBA.size() < (size_t)w * (size_t)h * 4) return;
	memset(sEdHist, 0, sizeof sEdHist);
	sEdClipLow = sEdClipHigh = 0;
	const size_t total = (size_t)w * (size_t)h;
	const size_t stride = total > 500000 ? 2 : 1;
	for (size_t i = 0; i < total; i += stride) {
		const uint8_t r = sEdPreviewRGBA[i * 4 + 0];
		const uint8_t g = sEdPreviewRGBA[i * 4 + 1];
		const uint8_t b = sEdPreviewRGBA[i * 4 + 2];
		sEdHist[0][r >> 2]++;
		sEdHist[1][g >> 2]++;
		sEdHist[2][b >> 2]++;
		if (r <= 2 && g <= 2 && b <= 2) sEdClipLow++;
		if (r >= 253 && g >= 253 && b >= 253) sEdClipHigh++;
	}
	sEdHistDirty = false;
}

static void edRebuildPreview() {
	if (sEdSrcProxy.w <= 0 || sEdSrcProxy.h <= 0) return;
	if (sEdBaseDirty || sEdGradedBase.w <= 0 || sEdGradedBase.h <= 0 || sEdBaseRGBA.size() != (size_t)sEdGradedBase.w * (size_t)sEdGradedBase.h * 4) {
		photo_io::ImageRGBA16 geo;
		edTransformGeo(sEdSrcProxy, sEdParams.rot90, sEdParams.flipH, sEdParams.flipV, &geo);
		if (sEdTool == PT_CROP) sEdGradedBase = std::move(geo);
		else edCropImage(geo, sEdParams.cx0, sEdParams.cy0, sEdParams.cx1, sEdParams.cy1, &sEdGradedBase);
		edApplyColorGrading(&sEdGradedBase, sEdParams);
		const int bw = sEdGradedBase.w, bh = sEdGradedBase.h;
		sEdBaseRGBA.resize((size_t)bw * (size_t)bh * 4);
		for (size_t i = 0; i < sEdBaseRGBA.size(); i++) {
			sEdBaseRGBA[i] = (uint8_t)((sEdGradedBase.px[i] + 128) / 257);
		}
		sEdBaseDirty = false;
		sEdMarkupDirty = true;
		sEdHistDirty = true;
	}
	if (!sEdMarkupDirty) {
		if (sEdParams.showHist && sEdHistDirty) edComputeHistogram();
		return;
	}
	const int w = sEdGradedBase.w, h = sEdGradedBase.h;
	const size_t bytes = (size_t)w * (size_t)h * 4;
	sEdPreviewRGBA.resize(bytes);
	memcpy(sEdPreviewRGBA.data(), sEdBaseRGBA.data(), bytes);

	const bool liveOn = edIsLiveOverlayActive();
	sEdLiveBaked = liveOn;
	const std::vector<uint8_t>* skipPtr = nullptr;
	if (liveOn && !sEdStrokes.empty()) {
		sEdLiveSkipMask.assign(sEdStrokes.size(), 0);
		if (sEdDrawingStroke) sEdLiveSkipMask.back() = 1;
		if (sEdSelDrag >= 1 && sEdSelDrag <= 11 && sEdSelDrag != 7) {
			for (int id : sEdSelIds)
				if (id >= 0 && id < (int)sEdLiveSkipMask.size()) sEdLiveSkipMask[id] = 1;
		}
		if (sEdEditTextIdx >= 0 && sEdEditTextIdx < (int)sEdLiveSkipMask.size()) sEdLiveSkipMask[sEdEditTextIdx] = 1;
		skipPtr = &sEdLiveSkipMask;
	}
	if (!sEdStrokes.empty()) {
		sEdMarkupLayer.resize(bytes);
		memset(sEdMarkupLayer.data(), 0, bytes);
		int mx0 = 0, my0 = 0, mx1 = -1, my1 = -1;
		edRasterizeStrokesToLayer(sEdMarkupLayer.data(), w, h, sEdStrokes, skipPtr, &mx0, &my0, &mx1, &my1);
		if (mx0 <= mx1 && my0 <= my1) {
			for (int y = my0; y <= my1; y++) {
				const uint8_t* lRow = sEdMarkupLayer.data() + ((size_t)y * w) * 4;
				uint8_t* dRow = sEdPreviewRGBA.data() + ((size_t)y * w) * 4;
				for (int x = mx0; x <= mx1; x++) {
					const uint8_t la = lRow[x * 4 + 3];
					if (!la) continue;
					uint8_t* dst = dRow + x * 4;
					if (la == 255) {
						dst[0] = lRow[x * 4 + 0];
						dst[1] = lRow[x * 4 + 1];
						dst[2] = lRow[x * 4 + 2];
					} else {
						const float sa = la / 255.0f;
						const float sr = lRow[x * 4 + 0], sg = lRow[x * 4 + 1], sb = lRow[x * 4 + 2];
						const float mixR = fmaxf(dst[0] * (1.0f - sa) + sr * sa, dst[0] * 0.62f + sr * 0.38f * sa);
						const float mixG = fmaxf(dst[1] * (1.0f - sa) + sg * sa, dst[1] * 0.62f + sg * 0.38f * sa);
						const float mixB = fmaxf(dst[2] * (1.0f - sa) + sb * sa, dst[2] * 0.62f + sb * 0.38f * sa);
						dst[0] = (uint8_t)clampf(mixR, 0.0f, 255.0f);
						dst[1] = (uint8_t)clampf(mixG, 0.0f, 255.0f);
						dst[2] = (uint8_t)clampf(mixB, 0.0f, 255.0f);
					}
				}
			}
		}
	}
	if (sEdTool != PT_CROP && sEdParams.stampOn) edCompositeStamp8(sEdPreviewRGBA.data(), w, h);

	// Ping-pong double buffer so GPU scanout never reads a texture mid-upload.
	if (!sEdPreviewTex[0] || !sEdPreviewTex[1] || sEdPrevW != w || sEdPrevH != h) {
		photo_io::destroyPreviewTex(sEdPreviewTex[0]);
		photo_io::destroyPreviewTex(sEdPreviewTex[1]);
		sEdPreviewTex[0] = photo_io::createPreviewTex(w, h);
		sEdPreviewTex[1] = photo_io::createPreviewTex(w, h);
		sEdPrevW = w;
		sEdPrevH = h;
		sEdPrevTexIdx = 0;
		if (sEdPreviewTex[0]) photo_io::updatePreviewTex(sEdPreviewTex[0], sEdPreviewRGBA.data(), w, h);
	} else {
		const int back = sEdPrevTexIdx ^ 1;
		if (sEdPreviewTex[back]) photo_io::updatePreviewTex(sEdPreviewTex[back], sEdPreviewRGBA.data(), w, h);
		sEdPrevTexIdx = back;
	}
	sEdMarkupDirty = false;
	sEdHistDirty = true;
	if (sEdParams.showHist) edComputeHistogram();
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

static int edPreviewMaxDim() {
	if (gSave.edPreviewQual == 1) {
		const int w = (int)std::lround(sEdSrcFull.w * 0.75f);
		return std::max(160, std::min(w, 960));
	}
	if (gSave.edPreviewQual == 2) {
		const int w = (int)std::lround(sEdSrcFull.w * 0.50f);
		return std::max(160, std::min(w, 640));
	}
	return std::max(160, sEdSrcFull.w);  // 0 = 100% native full resolution
}

static void edRebuildProxyTexture() {
	if (sEdSrcFull.w <= 0 || sEdSrcFull.h <= 0) return;
	const int maxProxy = edPreviewMaxDim();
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
	sEdBaseDirty = true;
	sEdMarkupDirty = true;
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

	edRebuildProxyTexture();
	port::textEdStop();
	sEdEditTextIdx = -1;
	sEdTextCaret = sEdTextSelAnchor = 0;
	sEdTextSelecting = false;
	sEdTextCtxOpen = false;
	sEdErasing = false;
	sEdEraseUndoPending = false;
	sEdSelIds.clear();
	sEdSelDrag = 0;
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
	sEdBaseDirty = true;
	sEdMarkupDirty = true;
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
	sEdBaseDirty = true;
	sEdExpEstDirty = true;
}

// ---- Dual Studio Palette (Light Studio / Dark Charcoal Slate + Cobalt accent) ----
static inline bool edIsDark() { return gSave.edDarkTheme != 0; }
static inline u32 edCanvasBg() { return edIsDark() ? rgba(17, 21, 28, 255) : rgba(232, 236, 241, 255); }
static inline u32 edSurface() { return edIsDark() ? rgba(26, 32, 43, 255) : rgba(255, 255, 255, 255); }
static inline u32 edCardBg() { return edIsDark() ? rgba(34, 41, 56, 255) : rgba(247, 249, 252, 255); }
static inline u32 edSegTrack() { return edIsDark() ? rgba(20, 25, 34, 255) : rgba(238, 242, 246, 255); }
static inline u32 edHoverBg() { return edIsDark() ? rgba(42, 51, 68, 255) : rgba(241, 245, 249, 255); }
static inline u32 edBorder() { return edIsDark() ? rgba(46, 55, 72, 255) : rgba(223, 228, 236, 255); }
static inline u32 edCardBorder() { return edIsDark() ? rgba(52, 62, 82, 255) : rgba(230, 235, 242, 255); }
static inline u32 edBorderStrong() { return edIsDark() ? rgba(71, 85, 105, 255) : rgba(203, 213, 225, 255); }
static inline u32 edInk() { return edIsDark() ? rgba(241, 245, 249, 255) : rgba(24, 32, 44, 255); }
static inline u32 edMuted() { return edIsDark() ? rgba(148, 163, 184, 255) : rgba(96, 110, 130, 255); }
static inline u32 edDisabledInk() { return edIsDark() ? rgba(90, 102, 122, 255) : rgba(168, 178, 194, 255); }
static inline u32 edAccent() { return edIsDark() ? rgba(59, 130, 246, 255) : rgba(37, 99, 235, 255); }
static inline u32 edAccentHover() { return edIsDark() ? rgba(37, 99, 235, 255) : rgba(29, 78, 216, 255); }
static inline u32 edAccentSoft() { return edIsDark() ? rgba(30, 58, 108, 255) : rgba(239, 244, 255, 255); }
static inline u32 edAccentRing() { return edIsDark() ? rgba(59, 130, 246, 140) : rgba(191, 219, 254, 255); }
static inline u32 edTrackOff() { return edIsDark() ? rgba(51, 61, 79, 255) : rgba(226, 232, 240, 255); }
static inline u32 edDividerSoft() { return edIsDark() ? rgba(42, 50, 66, 255) : rgba(237, 241, 247, 255); }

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
	const float sideFrac = 0.265f;
	L.sideW = clampf(ww * sideFrac, 146.0f, 198.0f);
	L.canvasW = ww - L.sideW;
	L.canvasX = wx;
	L.canvasY = wy + L.topH;
	L.canvasH = wh - L.topH;
	L.sideX = wx + L.canvasW;
	L.sideY = wy + L.topH;
	L.sideH = wh - L.topH;
	L.pad = 10.0f;
	L.innerX = L.sideX + L.pad;
	L.innerW = L.sideW - L.pad * 2.0f;

	// Toolbar adaptive packing: icon-only mode tabs + 9 compact utility icons
	L.backX = wx + 8.0f;
	L.backW = 24.0f;
	L.exportW = 58.0f;
	L.saveW = 48.0f;
	L.exportX = wx + ww - 8.0f - L.exportW;
	L.saveX = L.exportX - 6.0f - L.saveW;

	const float availMid = L.saveX - 8.0f - (L.backX + L.backW + 8.0f);
	L.utilW = 21.0f;
	L.utilStep = 23.0f;
	const float utilClusterW = 9.0f * L.utilStep + 14.0f;  // 9 icons + divider gaps
	L.segW = 128.0f;
	L.segH = 24.0f;
	L.segY = wy + (L.topH - L.segH) * 0.5f;
	L.segBtnW = (L.segW - 4.0f) * 0.25f;

	const float midGroupW = L.segW + 12.0f + utilClusterW;
	const float midStart = (L.backX + L.backW + 10.0f) + fmaxf(0.0f, (availMid - midGroupW) * 0.45f);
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
	// Visual divider gaps: Undo/Redo (0,1) | Compare/Fit/200% (2,3,4) | Stamp/Hist (5,6) | Quality/Theme (7,8)
	float x = L.utilX + idx * L.utilStep;
	if (idx >= 2) x += 4.0f;
	if (idx >= 5) x += 4.0f;
	if (idx >= 7) x += 4.0f;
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
	EI_HIGHLIGHT, EI_ERASER, EI_LINE, EI_ARROW, EI_BOX, EI_TEXT, EI_SELECT,
	EI_QUALITY, EI_MOON, EI_SUN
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
		case EI_TEXT:
			gfx::rect(x + 1.4f, y + 1.5f, s - 2.8f, 1.6f, col);
			gfx::rect(cx - 0.85f, y + 2.0f, 1.7f, s - 3.2f, col);
			gfx::rect(cx - 2.1f, y + s - 2.4f, 4.2f, 1.1f, col);
			break;
		case EI_SELECT:
			gfx::tri(x + 2.2f, y + 1.0f, col, x + 2.2f, y + s - 2.0f, col, x + s - 2.0f, y + s * 0.62f, col);
			gfx::tri(x + 4.3f, y + s * 0.56f, col, x + 6.0f, y + s * 0.50f, col, x + s * 0.72f, y + s - 0.9f, col);
			gfx::tri(x + 4.3f, y + s * 0.56f, col, x + s * 0.72f, y + s - 0.9f, col, x + s * 0.56f, y + s - 0.6f, col);
			break;
		case EI_QUALITY: {
			// Crisp spark/resolution gauge diamond + corner ticks
			edRoundBorder(x + 1.2f, y + 1.6f, s - 2.4f, s - 3.2f, 1.8f, 1.1f, col);
			gfx::rect(x + 2.8f, y + 3.4f, 2.2f, 2.2f, col);
			gfx::rect(x + s - 5.0f, y + 3.4f, 2.2f, 2.2f, withAlpha(col, 0.55f));
			gfx::rect(x + 2.8f, y + s - 5.6f, 2.2f, 2.2f, withAlpha(col, 0.55f));
			gfx::rect(x + s - 5.0f, y + s - 5.6f, 2.2f, 2.2f, col);
			break;
		}
		case EI_MOON: {
			// Crescent moon: outer disc minus offset cutout tinted to toolbar surface
			const float mr = s * 0.38f;
			edFillCircle(cx - 0.4f, cy, mr, col);
			edFillCircle(cx + mr * 0.52f, cy - mr * 0.30f, mr * 0.80f, edSurface());
			break;
		}
		case EI_SUN: {
			const float sr = s * 0.21f;
			edFillCircle(cx, cy, sr, col);
			for (int i = 0; i < 8; i++) {
				const float a = i * 0.785398163f;
				const float r0 = sr + 1.4f, r1 = s * 0.46f;
				gfx::rect(cx + cosf(a) * ((r0 + r1) * 0.5f) - 0.65f, cy + sinf(a) * ((r0 + r1) * 0.5f) - 0.65f, 1.3f, 1.3f, col);
			}
			break;
		}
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
	const bool hvr = !sEdSaveModal && !sEdExportModal && !sEdTextCtxOpen && edCheckHover(x, y, w, h, tip);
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
			edSoftShadow(x, y, w, h, r, 2.0f, edIsDark() ? 55.0f : 24.0f);
			bg = edIsDark() ? edCardBg() : edSurface();
			bd = edCardBorder();
			fg = edInk();
			icCol = edAccent();
		} else {
			bg = hvr ? (edIsDark() ? rgba(255, 255, 255, 20) : rgba(255, 255, 255, 130)) : rgba(0, 0, 0, 0);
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

static void edDrawLineSegScreen(float x0, float y0, float x1, float y1, float thick, u32 col) {
	const float dx = x1 - x0, dy = y1 - y0;
	const float len = sqrtf(dx * dx + dy * dy);
	if (len < 0.1f) return;
	const float nx = (-dy / len) * thick * 0.5f;
	const float ny = (dx / len) * thick * 0.5f;
	gfx::tri(x0 + nx, y0 + ny, col, x1 + nx, y1 + ny, col, x1 - nx, y1 - ny, col);
	gfx::tri(x0 + nx, y0 + ny, col, x1 - nx, y1 - ny, col, x0 - nx, y0 - ny, col);
}

static void edDrawStrokeGPU(const MarkupStroke& st, float sx, float sy, float sw, float sh, int imgW, int imgH) {
	if (st.pts.empty() || imgW <= 0 || imgH <= 0 || st.kind == MK_ERASER) return;
	const float kx = sw / (float)imgW, ky = sh / (float)imgH;
	const u32 baseCol = kMarkupColors[st.colorIdx & 3];
	const u32 col = (st.kind == MK_HIGHLIGHT) ? withAlpha(baseCol, 0.36f) : baseCol;
	const float radImg = edStrokePixelRad(st, imgW);
	const float radScr = fmaxf(0.8f, radImg * kx);
	auto seg = [&](float ax, float ay, float bx, float by, float r) {
		const float x0 = sx + ax * kx, y0 = sy + ay * ky;
		const float x1 = sx + bx * kx, y1 = sy + by * ky;
		edDrawLineSegScreen(x0, y0, x1, y1, r * 2.0f, col);
		edFillCircle(x0, y0, r, col);
		edFillCircle(x1, y1, r, col);
	};
	if (st.kind == MK_TEXT) {
		if (st.text.empty()) return;
		const float pxH = fmaxf(10.0f, st.size * 1.4f * ((float)imgW / 1000.0f));
		float rawW = 0.0f, rawH = pxH;
		edMeasureSansText(st.text.c_str(), pxH, &rawW, &rawH);
		const float k = pxH / 8.0f;
		const float strokeR = std::max(0.75f, pxH * 0.060f * (fabsf(st.scaleX) + fabsf(st.scaleY)) * 0.5f) * kx;
		const float tcx = st.pts[0].u * imgW + st.offU * imgW;
		const float tcy = st.pts[0].v * imgH + st.offV * imgH;
		const float cs = cosf(st.rot), sn = sinf(st.rot);
		auto xform = [&](float lx, float ly, float* ox, float* oy) {
			const float px = lx * st.scaleX, py = ly * st.scaleY;
			*ox = tcx + px * cs - py * sn;
			*oy = tcy + px * sn + py * cs;
		};
		float penX = -rawW * 0.5f;
		const float baseTopY = -rawH * 0.5f;
		for (const char* s = st.text.c_str(); *s; s++) {
			const char* poly = "";
			float minX = 0.0f, adv = 0.0f;
			edSansGlyphMetrics(*s, &poly, &minX, &adv);
			const float xShift = penX + (0.95f - minX) * k;
			const char* p = poly;
			while (*p) {
				int px0 = -1, py0 = -1;
				while (*p && *p != ';') {
					const int gx = p[0] - '0', gy = p[1] - '0';
					p += (p[1] ? 2 : 1);
					if (px0 >= 0) {
						float x0, y0, x1, y1;
						xform(xShift + px0 * k, baseTopY + py0 * k, &x0, &y0);
						xform(xShift + gx * k, baseTopY + gy * k, &x1, &y1);
						seg(x0, y0, x1, y1, strokeR);
					} else if (!*p || *p == ';') {
						float x0, y0;
						xform(xShift + gx * k, baseTopY + gy * k, &x0, &y0);
						edFillCircle(sx + x0 * kx, sy + y0 * ky, strokeR, col);
					}
					px0 = gx; py0 = gy;
				}
				if (*p == ';') p++;
			}
			penX += adv * k;
		}
	} else if (st.kind == MK_PENCIL || st.kind == MK_HIGHLIGHT) {
		if (st.pts.size() == 1) {
			float x0, y0;
			edTransformStrokePt(st, imgW, imgH, st.pts[0].u * imgW, st.pts[0].v * imgH, &x0, &y0);
			edFillCircle(sx + x0 * kx, sy + y0 * ky, radScr, col);
		} else {
			for (size_t i = 1; i < st.pts.size(); i++) {
				float x0, y0, x1, y1;
				edTransformStrokePt(st, imgW, imgH, st.pts[i - 1].u * imgW, st.pts[i - 1].v * imgH, &x0, &y0);
				edTransformStrokePt(st, imgW, imgH, st.pts[i].u * imgW, st.pts[i].v * imgH, &x1, &y1);
				seg(x0, y0, x1, y1, radScr);
			}
		}
	} else if (st.pts.size() >= 2) {
		float x0, y0, x1, y1;
		edTransformStrokePt(st, imgW, imgH, st.pts.front().u * imgW, st.pts.front().v * imgH, &x0, &y0);
		edTransformStrokePt(st, imgW, imgH, st.pts.back().u * imgW, st.pts.back().v * imgH, &x1, &y1);
		if (st.kind == MK_LINE) {
			seg(x0, y0, x1, y1, radScr);
		} else if (st.kind == MK_ARROW) {
			seg(x0, y0, x1, y1, radScr);
			const float ang = atan2f(y1 - y0, x1 - x0);
			const float head = std::max(10.0f, radImg * 4.5f);
			seg(x1, y1, x1 - cosf(ang - 0.5f) * head, y1 - sinf(ang - 0.5f) * head, radScr);
			seg(x1, y1, x1 - cosf(ang + 0.5f) * head, y1 - sinf(ang + 0.5f) * head, radScr);
		} else if (st.kind == MK_BOX) {
			float c0x, c0y, c1x, c1y, c2x, c2y, c3x, c3y;
			const float u0 = st.pts.front().u * imgW, v0 = st.pts.front().v * imgH;
			const float u1 = st.pts.back().u * imgW, v1 = st.pts.back().v * imgH;
			edTransformStrokePt(st, imgW, imgH, u0, v0, &c0x, &c0y);
			edTransformStrokePt(st, imgW, imgH, u1, v0, &c1x, &c1y);
			edTransformStrokePt(st, imgW, imgH, u1, v1, &c2x, &c2y);
			edTransformStrokePt(st, imgW, imgH, u0, v1, &c3x, &c3y);
			seg(c0x, c0y, c1x, c1y, radScr);
			seg(c1x, c1y, c2x, c2y, radScr);
			seg(c2x, c2y, c3x, c3y, radScr);
			seg(c3x, c3y, c0x, c0y, radScr);
		}
	}
}

static void edSelCornersScreen(float sx, float sy, float sw, float sh, int imgW, int imgH,
                               float outX[4], float outY[4], float* outRotX, float* outRotY,
                               float* outPivX, float* outPivY) {
	const float kx = sw / fmaxf(1.0f, (float)imgW);
	const float ky = sh / fmaxf(1.0f, (float)imgH);
	const float pcx = sx + sEdSelPivotX * kx;
	const float pcy = sy + sEdSelPivotY * ky;
	const float hw = sEdSelHW * kx;
	const float hh = sEdSelHH * ky;
	const float cs = cosf(sEdSelRot), sn = sinf(sEdSelRot);
	const float lx[4] = {-hw, hw, -hw, hw};
	const float ly[4] = {-hh, -hh, hh, hh};
	for (int i = 0; i < 4; i++) {
		outX[i] = pcx + lx[i] * cs - ly[i] * sn;
		outY[i] = pcy + lx[i] * sn + ly[i] * cs;
	}
	const float stem = 16.0f;
	*outRotX = pcx - (-hh - stem) * sn;
	*outRotY = pcy + (-hh - stem) * cs;
	*outPivX = pcx;
	*outPivY = pcy;
}

static void edSelEdgesScreen(const float gx[4], const float gy[4], float outEx[4], float outEy[4]) {
	// Order: 0 Top (TL-TR), 1 Right (TR-BR), 2 Bottom (BL-BR), 3 Left (TL-BL)
	outEx[0] = (gx[0] + gx[1]) * 0.5f; outEy[0] = (gy[0] + gy[1]) * 0.5f;
	outEx[1] = (gx[1] + gx[3]) * 0.5f; outEy[1] = (gy[1] + gy[3]) * 0.5f;
	outEx[2] = (gx[2] + gx[3]) * 0.5f; outEy[2] = (gy[2] + gy[3]) * 0.5f;
	outEx[3] = (gx[0] + gx[2]) * 0.5f; outEy[3] = (gy[0] + gy[2]) * 0.5f;
}

static void edTextCtxBounds(float wx, float wy, float ww, float wh, float* ox, float* oy, float* ow, float* oh) {
	*ow = 94.0f;
	*oh = 5.0f * 20.0f + 8.0f;
	*ox = clampf(sEdTextCtxX, wx + 4.0f, wx + ww - *ow - 4.0f);
	*oy = clampf(sEdTextCtxY, wy + 38.0f, wy + wh - *oh - 4.0f);
}

static void drawPhotoEditorOverlay() {
	if (sScreen != SCREEN_PHOTO_EDITOR) return;
	sEdTooltip = nullptr;
	float wx, wy, ww, wh;
	gfx::beginCorner();
	gfx::windowArea(&wx, &wy, &ww, &wh);
	const EdLayout L = edComputeLayout(wx, wy, ww, wh);

	// Dual Studio canvas backdrop
	gfx::rect(wx, wy, ww, wh, edCanvasBg());

	// Crisp top bar with hairline separator
	gfx::rect(wx, wy, ww, L.topH, edSurface());
	gfx::rect(wx, wy + L.topH - 1.0f, ww, 1.0f, edBorder());

	// Back button
	edBtn(L.backX, wy + 6.0f, L.backW, 22.0f, "", false, false, EI_BACK, "Back", EBS_GHOST, 5.0f);

	// Centered icon-only segmented tool switcher (prevents text clipping on narrow windows)
	edRoundRect(L.segX, L.segY, L.segW, L.segH, 6.5f, edSegTrack());
	static const int toolIcons[4] = {EI_CROP, EI_MARKUP, EI_FILTERS, EI_COLOR};
	static const char* const toolTips[4] = {"Crop", "Markup", "Filters", "Color"};
	for (int i = 0; i < 4; i++) {
		edBtn(L.segX + 2.0f + i * L.segBtnW, L.segY + 2.0f, L.segBtnW, L.segH - 4.0f,
		      "", sEdTool == i, false, toolIcons[i], toolTips[i], EBS_SEGMENT, 5.0f);
	}

	// Utility ghost icon cluster (with Preview Quality & Moon/Sun Theme toggle)
	const float uY = wy + 6.5f;
	static const char* const kQualTips[3] = {"Preview Quality (100%)", "Preview Quality (75%)", "Preview Quality (50%)"};
	edBtn(edUtilBtnX(L, 0), uY, L.utilW, 21.0f, "", false, sEdUndo.empty(), EI_UNDO, "Undo", EBS_GHOST, 4.5f);
	edBtn(edUtilBtnX(L, 1), uY, L.utilW, 21.0f, "", false, sEdRedo.empty(), EI_REDO, "Redo", EBS_GHOST, 4.5f);
	gfx::rect(edUtilBtnX(L, 1) + L.utilW + 2.5f, wy + 10.0f, 1.0f, 14.0f, edBorder());
	edBtn(edUtilBtnX(L, 2), uY, L.utilW, 21.0f, "", sEdCompareHeld, false, EI_ORIG, "Original", EBS_GHOST, 4.5f);
	edBtn(edUtilBtnX(L, 3), uY, L.utilW, 21.0f, "", sEdZoom <= 1.01f, false, EI_FIT, "Fit", EBS_GHOST, 4.5f);
	edBtn(edUtilBtnX(L, 4), uY, L.utilW, 21.0f, "", fabsf(sEdZoom - 2.0f) < 0.05f, false, EI_ZOOM, "Zoom 200%", EBS_GHOST, 4.5f);
	gfx::rect(edUtilBtnX(L, 4) + L.utilW + 2.5f, wy + 10.0f, 1.0f, 14.0f, edBorder());
	edBtn(edUtilBtnX(L, 5), uY, L.utilW, 21.0f, "", sEdParams.stampOn, false, EI_STAMP, "Watermark", EBS_GHOST, 4.5f);
	edBtn(edUtilBtnX(L, 6), uY, L.utilW, 21.0f, "", sEdParams.showHist, false, EI_HIST, "Histogram", EBS_GHOST, 4.5f);
	gfx::rect(edUtilBtnX(L, 6) + L.utilW + 2.5f, wy + 10.0f, 1.0f, 14.0f, edBorder());
	edBtn(edUtilBtnX(L, 7), uY, L.utilW, 21.0f, "", gSave.edPreviewQual != 0, false, EI_QUALITY, kQualTips[gSave.edPreviewQual % 3], EBS_GHOST, 4.5f);
	edBtn(edUtilBtnX(L, 8), uY, L.utilW, 21.0f, "", false, false, edIsDark() ? EI_MOON : EI_SUN, edIsDark() ? "Dark Theme" : "Light Theme", EBS_GHOST, 4.5f);

	// Right action buttons: secondary Save + primary Cobalt Export
	edBtn(L.saveX, wy + 6.0f, L.saveW, 22.0f, "Save", false, false, EI_SAVE, "Save", EBS_SECONDARY, 5.5f);
	edBtn(L.exportX, wy + 6.0f, L.exportW, 22.0f, "Export", true, false, EI_EXPORT, "Export", EBS_PRIMARY, 5.5f);

	// Canvas workspace with soft drop-shadow framed photo (read front ping-pong buffer only)
	float cx, cy, cw, ch, sx, sy, sw, sh;
	edCanvasRect(wx, wy, ww, wh, &cx, &cy, &cw, &ch, &sx, &sy, &sw, &sh);
	gfx::setClip(cx, cy, cw, ch);
	void* showTex = sEdCompareHeld ? sEdOrigTex : sEdPreviewTex[sEdPrevTexIdx];
	if (showTex) {
		edSoftShadow(sx, sy, sw, sh, 2.0f, 5.0f, edIsDark() ? 75.0f : 44.0f);
		gfx::rect(sx - 1.0f, sy - 1.0f, sw + 2.0f, sh + 2.0f, edIsDark() ? edBorder() : edSurface());
		gfx::drawExternal(showTex, sx, sy, sw, sh);
	}

	// Zero-lag GPU live overlay for strokes actively being drawn, dragged, rotated, scaled, or typed
	if (!sEdCompareHeld && sEdLiveBaked && sEdPrevW > 0 && sEdPrevH > 0) {
		for (size_t i = 0; i < sEdStrokes.size() && i < sEdLiveSkipMask.size(); i++) {
			if (sEdLiveSkipMask[i]) edDrawStrokeGPU(sEdStrokes[i], sx, sy, sw, sh, sEdPrevW, sEdPrevH);
		}
	}

	// Live Text Box focus frame, character selection highlight & blinking caret
	if (!sEdCompareHeld && sEdEditTextIdx >= 0 && sEdEditTextIdx < (int)sEdStrokes.size() && sEdPrevW > 0 && sEdPrevH > 0) {
		const auto& st = sEdStrokes[sEdEditTextIdx];
		if (st.kind == MK_TEXT && !st.pts.empty()) {
			const float pxH = fmaxf(10.0f, st.size * 1.4f * ((float)sEdPrevW / 1000.0f));
			float tw = 0.0f, th = pxH;
			edMeasureSansText(st.text.c_str(), pxH, &tw, &th);
			const float kx = sw / (float)sEdPrevW, ky = sh / (float)sEdPrevH;
			const float pcx = sx + (st.pts[0].u + st.offU) * sw;
			const float pcy = sy + (st.pts[0].v + st.offV) * sh;
			const float padX = fmaxf(6.0f, pxH * 0.22f * fabsf(st.scaleX) * kx);
			const float hw = fmaxf(10.0f, tw * 0.5f * fabsf(st.scaleX) * kx) + padX;
			const float hh = fmaxf(9.0f, th * 0.5f * fabsf(st.scaleY) * ky) + 4.0f;
			const float cs = cosf(st.rot), sn = sinf(st.rot);
			// Draw translucent Cobalt selection highlight behind selected chars
			const int len = (int)st.text.size();
			const int s0 = std::max(0, std::min(len, std::min(sEdTextSelAnchor, sEdTextCaret)));
			const int s1 = std::max(0, std::min(len, std::max(sEdTextSelAnchor, sEdTextCaret)));
			if (s1 > s0) {
				const float sx0 = edSansOffsetX(st.text.c_str(), pxH, s0) * st.scaleX * kx;
				const float sx1 = edSansOffsetX(st.text.c_str(), pxH, s1) * st.scaleX * kx;
				const float shh = fmaxf(6.0f, th * 0.48f * fabsf(st.scaleY) * ky);
				const u32 selCol = withAlpha(edAccent(), 0.32f);
				const float lxA = fminf(sx0, sx1), lxB = fmaxf(sx0, sx1);
				float qx[4], qy[4];
				const float qlx[4] = {lxA, lxB, lxB, lxA}, qly[4] = {-shh, -shh, shh, shh};
				for (int i = 0; i < 4; i++) {
					qx[i] = pcx + qlx[i] * cs - qly[i] * sn;
					qy[i] = pcy + qlx[i] * sn + qly[i] * cs;
				}
				gfx::tri(qx[0], qy[0], selCol, qx[1], qy[1], selCol, qx[2], qy[2], selCol);
				gfx::tri(qx[0], qy[0], selCol, qx[2], qy[2], selCol, qx[3], qy[3], selCol);
			}
			float bx[4], by[4];
			const float lx[4] = {-hw, hw, hw, -hw}, ly[4] = {-hh, -hh, hh, hh};
			for (int i = 0; i < 4; i++) {
				bx[i] = pcx + lx[i] * cs - ly[i] * sn;
				by[i] = pcy + lx[i] * sn + ly[i] * cs;
			}
			for (int i = 0; i < 4; i++) edDrawLineSegScreen(bx[i], by[i], bx[(i + 1) & 3], by[(i + 1) & 3], 1.4f, edAccent());
			if (fmodf(sEdCaretBlinkT, 1.0f) < 0.55f) {
				const int cIdx = std::max(0, std::min(len, sEdTextCaret));
				const float careX = edSansOffsetX(st.text.c_str(), pxH, cIdx) * st.scaleX * kx;
				const float chh = fmaxf(6.0f, th * 0.45f * fabsf(st.scaleY) * ky);
				edDrawLineSegScreen(pcx + careX * cs - (-chh) * sn, pcy + careX * sn + (-chh) * cs,
				                    pcx + careX * cs - chh * sn, pcy + careX * sn + chh * cs, 1.5f, edAccent());
			}
		}
	}

	// Free Transform Gizmo on Selector tool (corners + side-edge midpoint handles on shapes/brush strokes)
	if (sEdTool == PT_MARKUP && sEdMarkupKind == MK_SELECT && !sEdCompareHeld && sEdEditTextIdx < 0) {
		if (!sEdSelIds.empty() && sEdPrevW > 0 && sEdPrevH > 0) {
			float gx[4], gy[4], rx, ry, px, py;
			edSelCornersScreen(sx, sy, sw, sh, sEdPrevW, sEdPrevH, gx, gy, &rx, &ry, &px, &py);
			edDrawLineSegScreen(gx[0], gy[0], gx[1], gy[1], 1.4f, edAccent());
			edDrawLineSegScreen(gx[1], gy[1], gx[3], gy[3], 1.4f, edAccent());
			edDrawLineSegScreen(gx[3], gy[3], gx[2], gy[2], 1.4f, edAccent());
			edDrawLineSegScreen(gx[2], gy[2], gx[0], gy[0], 1.4f, edAccent());
			// Top rotate stem & handle
			edDrawLineSegScreen((gx[0] + gx[1]) * 0.5f, (gy[0] + gy[1]) * 0.5f, rx, ry, 1.3f, edAccent());
			edFillCircle(rx, ry + 0.8f, 5.2f, rgba(15, 23, 42, 55));
			edFillCircle(rx, ry, 4.7f, edSurface());
			edRoundBorder(rx - 4.7f, ry - 4.7f, 9.4f, 9.4f, 4.7f, 1.4f, edAccent());
			// Side-edge midpoint handles (for non-uniform 1-axis stretch on shapes/brush strokes)
			const bool isSingleText = (sEdSelIds.size() == 1 && sEdStrokes[sEdSelIds[0]].kind == MK_TEXT);
			if (!isSingleText) {
				float ex[4], ey[4];
				edSelEdgesScreen(gx, gy, ex, ey);
				for (int i = 0; i < 4; i++) {
					edFillCircle(ex[i], ey[i], 3.4f, edSurface());
					edRoundBorder(ex[i] - 3.4f, ey[i] - 3.4f, 6.8f, 6.8f, 3.4f, 1.2f, edAccent());
				}
			}
			for (int i = 0; i < 4; i++) {
				edFillCircle(gx[i], gy[i] + 0.8f, 4.9f, rgba(15, 23, 42, 55));
				edFillCircle(gx[i], gy[i], 4.4f, edSurface());
				edRoundBorder(gx[i] - 4.4f, gy[i] - 4.4f, 8.8f, 8.8f, 4.4f, 1.4f, edAccent());
			}
		}
		if (sEdSelDrag == 7) {
			const float mx0 = fminf(sEdMarqX0, sEdMarqX1), my0 = fminf(sEdMarqY0, sEdMarqY1);
			const float mw = fabsf(sEdMarqX1 - sEdMarqX0), mh = fabsf(sEdMarqY1 - sEdMarqY0);
			if (mw > 1.0f && mh > 1.0f) {
				gfx::rect(mx0, my0, mw, mh, rgba(37, 99, 235, 36));
				edRoundBorder(mx0, my0, mw, mh, 1.0f, 1.2f, edAccent());
			}
		}
	}

	// Live canvas cursor outline for Markup tools
	if (sEdTool == PT_MARKUP && !sEdSaveModal && !sEdExportModal && !sEdPanning &&
	    sEdHoverX >= cx && sEdHoverX <= cx + cw && sEdHoverY >= cy && sEdHoverY <= cy + ch) {
		if (sEdMarkupKind == MK_PENCIL || sEdMarkupKind == MK_HIGHLIGHT || sEdMarkupKind == MK_ERASER) {
			const float rScr = fmaxf(2.5f, sEdBrushSize * (sEdMarkupKind == MK_HIGHLIGHT ? 1.85f : 0.6f) * (sw / 1000.0f));
			if (sEdMarkupKind == MK_HIGHLIGHT) {
				edFillCircle(sEdHoverX, sEdHoverY, rScr, withAlpha(kMarkupColors[sEdColorIdx & 3], 0.24f));
			}
			edRoundBorder(sEdHoverX - rScr - 0.8f, sEdHoverY - rScr - 0.8f, (rScr + 0.8f) * 2.0f, (rScr + 0.8f) * 2.0f, rScr + 0.8f, 1.0f, rgba(15, 23, 42, 185));
			edRoundBorder(sEdHoverX - rScr, sEdHoverY - rScr, rScr * 2.0f, rScr * 2.0f, rScr, 1.0f, rgba(255, 255, 255, 235));
		} else if (sEdMarkupKind == MK_TEXT) {
			const float th = clampf(sEdBrushSize * 1.4f * (sw / 1000.0f), 11.0f, 26.0f);
			const float hh = th * 0.5f;
			// Dual-contrast I-beam text selector cursor
			gfx::rect(sEdHoverX - 1.5f, sEdHoverY - hh - 0.8f, 3.0f, th + 1.6f, rgba(15, 23, 42, 185));
			gfx::rect(sEdHoverX - 4.5f, sEdHoverY - hh - 1.0f, 9.0f, 2.4f, rgba(15, 23, 42, 185));
			gfx::rect(sEdHoverX - 4.5f, sEdHoverY + hh - 1.4f, 9.0f, 2.4f, rgba(15, 23, 42, 185));
			gfx::rect(sEdHoverX - 0.6f, sEdHoverY - hh, 1.2f, th, WHITE);
			gfx::rect(sEdHoverX - 3.6f, sEdHoverY - hh - 0.2f, 7.2f, 1.1f, WHITE);
			gfx::rect(sEdHoverX - 3.6f, sEdHoverY + hh - 0.9f, 7.2f, 1.1f, WHITE);
		} else if (sEdMarkupKind == MK_LINE || sEdMarkupKind == MK_ARROW || sEdMarkupKind == MK_BOX) {
			gfx::rect(sEdHoverX - 6.5f, sEdHoverY - 1.1f, 13.0f, 2.2f, rgba(15, 23, 42, 175));
			gfx::rect(sEdHoverX - 1.1f, sEdHoverY - 6.5f, 2.2f, 13.0f, rgba(15, 23, 42, 175));
			gfx::rect(sEdHoverX - 5.5f, sEdHoverY - 0.5f, 11.0f, 1.0f, WHITE);
			gfx::rect(sEdHoverX - 0.5f, sEdHoverY - 5.5f, 1.0f, 11.0f, WHITE);
		}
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
		const char* hint = "Middle-drag to pan";
		const float phw = gfx::textWidth(hint, 0.21f) + 14.0f;
		edRoundRect(phx, L.zoomY + 1.0f, phw, L.zoomH - 2.0f, 9.0f, withAlpha(edSurface(), 0.88f));
		edRoundBorder(phx, L.zoomY + 1.0f, phw, L.zoomH - 2.0f, 9.0f, 1.0f, edCardBorder());
		gfx::textPlain(hint, phx + phw * 0.5f, edTextMidY(L.zoomY + 1.0f, L.zoomH - 2.0f, 0.21f), 0.21f, edMuted(), ALIGN_CENTER);
	}

	// Optional frosted RGB Histogram card
	if (sEdParams.showHist) {
		const float hx = cx + cw - 118.0f, hy = cy + ch - 56.0f, hw = 106.0f, hh = 46.0f;
		edSoftShadow(hx, hy, hw, hh, 6.0f, 3.0f, edIsDark() ? 55.0f : 26.0f);
		edRoundRect(hx, hy, hw, hh, 6.0f, withAlpha(edSurface(), 0.94f));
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
		edBtn(x0 + 9.0f, c2y + 21.0f, hw, 22.0f, "Rotate 90", false, false, -1, nullptr, EBS_SECONDARY, 5.0f);
		edBtn(x0 + 14.0f + hw, c2y + 21.0f, hw, 22.0f, "Flip H", sEdParams.flipH, false, -1, nullptr, EBS_SECONDARY, 5.0f);
		edBtn(x0 + 9.0f, c2y + 47.0f, hw, 22.0f, "Flip V", sEdParams.flipV, false, -1, nullptr, EBS_SECONDARY, 5.0f);
		edBtn(x0 + 14.0f + hw, c2y + 47.0f, hw, 22.0f, "Reset", false, false, -1, nullptr, EBS_SECONDARY, 5.0f);

		edFitPlain("Drag corners to crop", x0 + iw * 0.5f, L.sideY + L.sideH - 19.0f, 0.21f, iw, edMuted(), ALIGN_CENTER);
	} else if (sEdTool == PT_MARKUP) {
		gfx::textPlain("Markup", x0, L.sideY + 12.0f, 0.30f, edInk(), ALIGN_LEFT);

		// Card 1: 2x4 Tools (including Select & Text)
		const float c1y = L.sideY + 28.0f, c1h = 114.0f;
		edRoundRect(x0, c1y, iw, c1h, 7.0f, edCardBg());
		edRoundBorder(x0, c1y, iw, c1h, 7.0f, 1.0f, edCardBorder());
		gfx::textPlain("TOOLS", x0 + 9.0f, c1y + 6.0f, 0.20f, edMuted(), ALIGN_LEFT);
		static const int kMkOrder[8] = {MK_SELECT, MK_TEXT, MK_PENCIL, MK_HIGHLIGHT, MK_ERASER, MK_LINE, MK_ARROW, MK_BOX};
		static const char* const kMkLbl[8] = {"Select", "Text", "Pencil", "Highlight", "Eraser", "Line", "Arrow", "Box"};
		static const int kMkIc[8] = {EI_SELECT, EI_TEXT, EI_MARKUP, EI_HIGHLIGHT, EI_ERASER, EI_LINE, EI_ARROW, EI_BOX};
		const float bw = (iw - 23.0f) * 0.5f;
		for (int i = 0; i < 8; i++) {
			edBtn(x0 + 9.0f + (i & 1) * (bw + 5.0f), c1y + 19.0f + (i >> 1) * 23.0f, bw, 20.0f,
			      kMkLbl[i], sEdMarkupKind == kMkOrder[i], false, kMkIc[i], nullptr, EBS_SECONDARY, 4.5f);
		}

		// Card 2: Color & Brush/Text Size
		const float c2y = c1y + c1h + 8.0f, c2h = 82.0f;
		edRoundRect(x0, c2y, iw, c2h, 7.0f, edCardBg());
		edRoundBorder(x0, c2y, iw, c2h, 7.0f, 1.0f, edCardBorder());
		char colLbl[32];
		snprintf(colLbl, sizeof colLbl, "INK  %s", kMarkupColorsName[sEdColorIdx & 3]);
		gfx::textPlain(colLbl, x0 + 9.0f, c2y + 6.5f, 0.20f, edMuted(), ALIGN_LEFT);
		for (int i = 0; i < 4; i++) {
			const float scx = x0 + 19.0f + i * 26.0f, scy = c2y + 29.0f;
			if (sEdColorIdx == i) edRoundBorder(scx - 10.5f, scy - 10.5f, 21.0f, 21.0f, 10.5f, 1.6f, edAccent());
			edFillCircle(scx, scy, 8.2f, edSurface());
			edFillCircle(scx, scy, 7.0f, kMarkupColors[i]);
			if (i == 3) edRoundBorder(scx - 7.0f, scy - 7.0f, 14.0f, 14.0f, 7.0f, 0.8f, rgba(0, 0, 0, 45));
		}
		gfx::textPlain(sEdMarkupKind == MK_TEXT ? "TEXT SIZE" : "BRUSH SIZE", x0 + 9.0f, c2y + 47.0f, 0.20f, edMuted(), ALIGN_LEFT);
		char szVal[16];
		snprintf(szVal, sizeof szVal, "%d px", (int)sEdBrushSize);
		gfx::textPlain(szVal, x0 + iw - 9.0f, c2y + 47.0f, 0.21f, edAccent(), ALIGN_RIGHT);
		edSliderTrack(x0 + 9.0f, c2y + 64.0f, iw - 18.0f, 4.0f, clampf((sEdBrushSize - 2.0f) / 28.0f, 0.0f, 1.0f), false);

		edBtn(x0, L.sideY + L.sideH - 32.0f, iw, 22.0f, "Clear Markup", false, sEdStrokes.empty(), EI_ERASER, nullptr, EBS_SECONDARY, 5.5f);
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
		gfx::textPlain("Color", x0, L.sideY + 12.0f, 0.30f, edInk(), ALIGN_LEFT);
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
		edBtn(x0, L.sideY + L.sideH - 32.0f, iw, 22.0f, "Reset All", false, false, -1, nullptr, EBS_SECONDARY, 5.5f);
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
		static const char* const kFmtS[3] = {"Lossless", "Compact", "Small"};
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
		gfx::textPlain(sEdHdr16 ? "16-bit HDR" : "8-bit SDR", px + 26.0f, hRy + 16.0f, 0.19f, edMuted(), ALIGN_LEFT);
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

	// Theme-matched right-click text box context menu
	if (sEdTextCtxOpen && !sEdSaveModal && !sEdExportModal) {
		float mx, my, mw, mh;
		edTextCtxBounds(wx, wy, ww, wh, &mx, &my, &mw, &mh);
		edSoftShadow(mx, my, mw, mh, 7.0f, 4.0f, edIsDark() ? 70.0f : 38.0f);
		edRoundRect(mx, my, mw, mh, 7.0f, edSurface());
		edRoundBorder(mx, my, mw, mh, 7.0f, 1.0f, edBorderStrong());
		static const char* const kCtxLbl[5] = {"Cut", "Copy", "Paste", "Select All", "Delete"};
		const bool hasSel = (sEdEditTextIdx >= 0 && sEdTextSelAnchor != sEdTextCaret);
		char clipTmp[8] = {};
		const bool hasClip = port::clipboardGet(clipTmp, sizeof clipTmp);
		for (int i = 0; i < 5; i++) {
			const float iy = my + 4.0f + i * 20.0f;
			const bool dis = (i == 0 && !hasSel) || (i == 1 && !hasSel) || (i == 2 && !hasClip);
			const bool hvr = !dis && sEdHoverX >= mx + 4.0f && sEdHoverX <= mx + mw - 4.0f && sEdHoverY >= iy && sEdHoverY <= iy + 19.0f;
			if (hvr) edRoundRect(mx + 4.0f, iy, mw - 8.0f, 19.0f, 4.5f, edAccentSoft());
			const u32 fg = dis ? edDisabledInk() : (i == 4 ? rgba(220, 68, 68, 255) : (hvr ? edAccent() : edInk()));
			gfx::textPlain(kCtxLbl[i], mx + 11.0f, edTextMidY(iy, 19.0f, 0.23f), 0.23f, fg, ALIGN_LEFT);
		}
	}

	// Crisp floating tooltip pill (adapts to Light/Dark theme)
	if (sEdTooltip && !sEdSaveModal && !sEdExportModal && !sEdTextCtxOpen) {
		const float tw = gfx::textWidth(sEdTooltip, 0.22f) + 14.0f;
		const float tx0 = clampf(sEdTipX - tw * 0.5f, wx + 6.0f, wx + ww - tw - 6.0f);
		const float ty0 = clampf(sEdTipY, wy + 4.0f, wy + wh - 22.0f);
		const u32 tipBg = edIsDark() ? rgba(51, 65, 85, 248) : rgba(30, 41, 59, 248);
		edSoftShadow(tx0, ty0, tw, 16.0f, 5.0f, 2.5f, 36.0f);
		edRoundRect(tx0, ty0, tw, 16.0f, 5.0f, tipBg);
		gfx::textPlain(sEdTooltip, tx0 + tw * 0.5f, edTextMidY(ty0, 16.0f, 0.22f), 0.22f, WHITE, ALIGN_CENTER);
	}

	if (sEdToastT > 0.0f && sEdToast[0]) {
		const float tw = gfx::textWidth(sEdToast, 0.26f) + 20.0f;
		const float tx0 = wx + (ww - tw) * 0.5f, ty0 = wy + wh - 30.0f;
		const u32 tstBg = edIsDark() ? rgba(51, 65, 85, 248) : rgba(30, 41, 59, 248);
		edSoftShadow(tx0, ty0, tw, 20.0f, 10.0f, 3.0f, 40.0f);
		edRoundRect(tx0, ty0, tw, 20.0f, 10.0f, tstBg);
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

static void edSelectAllMarkup(int imgW, int imgH) {
	std::vector<int> allIds;
	allIds.reserve(sEdStrokes.size());
	for (int i = 0; i < (int)sEdStrokes.size(); i++) {
		if (sEdStrokes[i].kind != MK_ERASER) allIds.push_back(i);
	}
	if (allIds.empty()) return;
	sEdMarkupKind = MK_SELECT;
	sEdSelIds = std::move(allIds);
	edRecomputeSelGroup(std::max(1, imgW), std::max(1, imgH));
}

static void edDeleteSelected() {
	if (sEdSelIds.empty()) return;
	edPushUndo();
	std::sort(sEdSelIds.begin(), sEdSelIds.end());
	sEdSelIds.erase(std::unique(sEdSelIds.begin(), sEdSelIds.end()), sEdSelIds.end());
	for (int i = (int)sEdSelIds.size() - 1; i >= 0; i--) {
		const int id = sEdSelIds[i];
		if (id >= 0 && id < (int)sEdStrokes.size()) sEdStrokes.erase(sEdStrokes.begin() + id);
	}
	sEdSelIds.clear();
	sEdSelDrag = 0;
	sEdLiveBaked = false;
	sEdMarkupDirty = true;
	sEdExpEstDirty = true;
}

static bool edTextDeleteSelection(std::string& s) {
	const int len = (int)s.size();
	const int s0 = std::max(0, std::min(len, std::min(sEdTextSelAnchor, sEdTextCaret)));
	const int s1 = std::max(0, std::min(len, std::max(sEdTextSelAnchor, sEdTextCaret)));
	if (s1 <= s0) return false;
	s.erase((size_t)s0, (size_t)(s1 - s0));
	sEdTextCaret = sEdTextSelAnchor = s0;
	return true;
}

static void edTextInsertStr(std::string& s, const char* ins) {
	if (!ins) return;
	edTextDeleteSelection(s);
	for (const char* p = ins; *p && s.size() < 120; p++) {
		const unsigned char c = (unsigned char)*p;
		if (c < 32 || c >= 127) continue;
		s.insert((size_t)std::max(0, std::min((int)s.size(), sEdTextCaret)), 1, (char)c);
		sEdTextCaret++;
		sEdTextSelAnchor = sEdTextCaret;
	}
}

static void edTextExecCtx(int item) {
	if (sEdEditTextIdx < 0 || sEdEditTextIdx >= (int)sEdStrokes.size()) return;
	std::string& s = sEdStrokes[sEdEditTextIdx].text;
	const int len = (int)s.size();
	const int s0 = std::max(0, std::min(len, std::min(sEdTextSelAnchor, sEdTextCaret)));
	const int s1 = std::max(0, std::min(len, std::max(sEdTextSelAnchor, sEdTextCaret)));
	if (item == 0 && s1 > s0) {  // Cut
		if (sEdTextEditUndoPending) { edPushUndo(); sEdTextEditUndoPending = false; }
		port::clipboardSet(s.substr((size_t)s0, (size_t)(s1 - s0)).c_str());
		edTextDeleteSelection(s);
	} else if (item == 1 && s1 > s0) {  // Copy
		port::clipboardSet(s.substr((size_t)s0, (size_t)(s1 - s0)).c_str());
	} else if (item == 2) {  // Paste
		char clip[256] = {};
		if (port::clipboardGet(clip, sizeof clip)) {
			if (sEdTextEditUndoPending) { edPushUndo(); sEdTextEditUndoPending = false; }
			edTextInsertStr(s, clip);
		}
	} else if (item == 3) {  // Select All
		sEdTextSelAnchor = 0;
		sEdTextCaret = (int)s.size();
	} else if (item == 4) {  // Delete
		const int delIdx = sEdEditTextIdx;
		port::textEdStop();
		sEdEditTextIdx = -1;
		sEdTextCaret = sEdTextSelAnchor = 0;
		sEdTextSelecting = false;
		sEdTextCtxOpen = false;
		if (delIdx >= 0 && delIdx < (int)sEdStrokes.size()) {
			edPushUndo();
			sEdStrokes.erase(sEdStrokes.begin() + delIdx);
		}
		sEdSelIds.clear();
		sEdMarkupDirty = true;
		sEdExpEstDirty = true;
		return;
	}
	sEdTextCtxOpen = false;
	sEdCaretBlinkT = 0.0f;
	if (item != 1 && item != 3 && !sEdLiveBaked) sEdMarkupDirty = true;
	sEdExpEstDirty = true;
}

static bool edHandleTextKey(const port::TextKeyEvent& ev) {
	if (sEdEditTextIdx < 0 || sEdEditTextIdx >= (int)sEdStrokes.size()) return false;
	std::string& s = sEdStrokes[sEdEditTextIdx].text;
	const int len = (int)s.size();
	sEdTextCaret = std::max(0, std::min(len, sEdTextCaret));
	sEdTextSelAnchor = std::max(0, std::min(len, sEdTextSelAnchor));
	bool changed = false;
	switch (ev.code) {
		case port::TKEY_CHAR:
			if (ev.ch >= 32 && ev.ch < 127) {
				if (sEdTextEditUndoPending) { edPushUndo(); sEdTextEditUndoPending = false; }
				char buf[2] = {ev.ch, 0};
				edTextInsertStr(s, buf);
				changed = true;
			}
			break;
		case port::TKEY_LEFT:
			if (!ev.shift && sEdTextCaret != sEdTextSelAnchor) {
				sEdTextCaret = sEdTextSelAnchor = std::min(sEdTextCaret, sEdTextSelAnchor);
			} else {
				if (sEdTextCaret > 0) sEdTextCaret--;
				if (!ev.shift) sEdTextSelAnchor = sEdTextCaret;
			}
			break;
		case port::TKEY_RIGHT:
			if (!ev.shift && sEdTextCaret != sEdTextSelAnchor) {
				sEdTextCaret = sEdTextSelAnchor = std::max(sEdTextCaret, sEdTextSelAnchor);
			} else {
				if (sEdTextCaret < len) sEdTextCaret++;
				if (!ev.shift) sEdTextSelAnchor = sEdTextCaret;
			}
			break;
		case port::TKEY_HOME:
			sEdTextCaret = 0;
			if (!ev.shift) sEdTextSelAnchor = 0;
			break;
		case port::TKEY_END:
			sEdTextCaret = len;
			if (!ev.shift) sEdTextSelAnchor = len;
			break;
		case port::TKEY_BACKSPACE:
			if (sEdTextCaret != sEdTextSelAnchor || sEdTextCaret > 0) {
				if (sEdTextEditUndoPending) { edPushUndo(); sEdTextEditUndoPending = false; }
			}
			if (edTextDeleteSelection(s)) changed = true;
			else if (sEdTextCaret > 0) {
				s.erase((size_t)(sEdTextCaret - 1), 1);
				sEdTextCaret--;
				sEdTextSelAnchor = sEdTextCaret;
				changed = true;
			}
			break;
		case port::TKEY_DELETE:
			if (sEdTextCaret != sEdTextSelAnchor || sEdTextCaret < len) {
				if (sEdTextEditUndoPending) { edPushUndo(); sEdTextEditUndoPending = false; }
			}
			if (edTextDeleteSelection(s)) changed = true;
			else if (sEdTextCaret < len) {
				s.erase((size_t)sEdTextCaret, 1);
				changed = true;
			}
			break;
		case port::TKEY_SELECT_ALL:
			sEdTextSelAnchor = 0;
			sEdTextCaret = len;
			break;
		case port::TKEY_COPY:
			edTextExecCtx(1);
			return false;
		case port::TKEY_CUT:
			edTextExecCtx(0);
			return false;
		case port::TKEY_PASTE:
			edTextExecCtx(2);
			return false;
		case port::TKEY_ENTER:
		case port::TKEY_ESC:
			edCommitTextEdit();
			return true;
		default:
			break;
	}
	sEdCaretBlinkT = 0.0f;
	if (changed) {
		if (!sEdLiveBaked) sEdMarkupDirty = true;
		sEdExpEstDirty = true;
	}
	return false;
}

static void updatePhotoEditor(const Input& in, bool wasTouching) {
	if (sEdToastT > 0.0f) sEdToastT = fmaxf(0.0f, sEdToastT - kDt);
	sEdCaretBlinkT += kDt;
	sEdHoverX = (float)in.tx;
	sEdHoverY = (float)in.ty;
	const bool tap = in.touching && !wasTouching;
	const bool release = !in.touching && wasTouching;
	sEdCompareHeld = (in.editorCmd & 4) != 0;

	auto finish = [&]() {
		if (sEdBaseDirty || sEdMarkupDirty) edRebuildPreview();
	};

	// Poll rich Sans-Serif text-box key events live while editing
	if (sEdEditTextIdx >= 0 && sEdEditTextIdx < (int)sEdStrokes.size()) {
		port::TextKeyEvent ev{};
		while (port::textEdPoll(&ev)) {
			if (edHandleTextKey(ev)) {
				finish();
				return;
			}
		}
	}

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
		finish();
		return;
	}

	float wx, wy, ww, wh;
	gfx::windowArea(&wx, &wy, &ww, &wh);
	const EdLayout L = edComputeLayout(wx, wy, ww, wh);

	if (in.editorCmd & 1) edDoUndo();
	if (in.editorCmd & 2) edDoRedo();
	if (in.editorCmd & 8) edZoomAt(sEdZoom * 1.2f, (float)in.tx, (float)in.ty, wx, wy, ww, wh);
	if (in.editorCmd & 16) edZoomAt(sEdZoom / 1.2f, (float)in.tx, (float)in.ty, wx, wy, ww, wh);
	if ((in.editorCmd & 128) && sEdEditTextIdx < 0 && !sEdSaveModal && !sEdExportModal && !sEdTextCtxOpen && sEdTool == PT_MARKUP) {
		edSelectAllMarkup(sEdPrevW > 0 ? sEdPrevW : sEdSrcProxy.w, sEdPrevH > 0 ? sEdPrevH : sEdSrcProxy.h);
		finish();
		return;
	}
	if ((in.editorCmd & 64) && sEdEditTextIdx < 0 && !sEdSaveModal && !sEdExportModal && !sEdTextCtxOpen && sEdTool == PT_MARKUP && !sEdSelIds.empty()) {
		edDeleteSelected();
		finish();
		return;
	}

	// Modals
	if (sEdSaveModal) {
		if ((in.down & KEY_B) || (in.editorCmd & 32)) { sEdSaveModal = false; finish(); return; }
		if (tap) {
			const float bw = (L.saveMw - 40.0f) * 0.5f;
			if (in.tx >= L.saveMx + 16.0f && in.tx <= L.saveMx + L.saveMw - 16.0f && in.ty >= L.saveMy + 46.0f && in.ty <= L.saveMy + 72.0f) {
				edSaveCopyOrOverwrite(false);
			} else if (in.ty >= L.saveMy + 80.0f && in.ty <= L.saveMy + 105.0f) {
				if (in.tx >= L.saveMx + 16.0f && in.tx <= L.saveMx + 16.0f + bw) edSaveCopyOrOverwrite(true);
				else if (in.tx >= L.saveMx + 24.0f + bw && in.tx <= L.saveMx + L.saveMw - 16.0f) sEdSaveModal = false;
			}
		}
		finish();
		return;
	}
	if (sEdExportModal) {
		if ((in.down & KEY_B) || (in.editorCmd & 32)) { sEdExportModal = false; finish(); return; }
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
		finish();
		return;
	}

	// Right-click text context menu interaction
	if (sEdTextCtxOpen) {
		if ((in.down & KEY_B) || (in.editorCmd & 32)) {
			sEdTextCtxOpen = false;
			finish();
			return;
		}
		if (tap) {
			float mx, my, mw, mh;
			edTextCtxBounds(wx, wy, ww, wh, &mx, &my, &mw, &mh);
			if (in.tx >= mx && in.tx <= mx + mw && in.ty >= my && in.ty <= my + mh) {
				const int item = (int)((in.ty - (my + 4.0f)) / 20.0f);
				if (item >= 0 && item < 5) edTextExecCtx(item);
			} else {
				sEdTextCtxOpen = false;
			}
			finish();
			return;
		}
		finish();
		return;
	}

	if ((in.down & KEY_B) || (in.editorCmd & 32)) {
		edCommitTextEdit();
		audio::click(0.5f);
		galRescan(sEdPath);
		goTo(SCREEN_GALLERY, -1);
		return;
	}

	// Toolbar click handling (exact match to EdLayout)
	if (tap && in.ty >= wy && in.ty <= wy + L.topH) {
		if (in.tx >= L.backX && in.tx <= L.backX + L.backW) {
			edCommitTextEdit();
			galRescan(sEdPath);
			goTo(SCREEN_GALLERY, -1);
			return;
		}
		if (in.ty >= L.segY && in.ty <= L.segY + L.segH && in.tx >= L.segX && in.tx <= L.segX + L.segW) {
			const int idx = (int)((in.tx - (L.segX + 2.0f)) / L.segBtnW);
			if (idx >= 0 && idx < 4) {
				edCommitTextEdit();
				const bool cropTransition = (sEdTool == PT_CROP || idx == PT_CROP) && (sEdTool != idx);
				sEdTool = idx;
				if (cropTransition) sEdBaseDirty = true;
				audio::click(0.45f);
				finish();
				return;
			}
		}
		for (int i = 0; i < 9; i++) {
			const float ux = edUtilBtnX(L, i);
			if (in.tx >= ux && in.tx <= ux + L.utilW) {
				if (i == 0) edDoUndo();
				else if (i == 1) edDoRedo();
				else if (i == 2) sEdCompareHeld = true;
				else if (i == 3) { sEdZoom = 1.0f; sEdPanX = sEdPanY = 0.0f; }
				else if (i == 4) edZoomAt(2.0f, L.canvasX + L.canvasW * 0.5f, L.canvasY + L.canvasH * 0.5f, wx, wy, ww, wh);
				else if (i == 5) { edPushUndo(); sEdParams.stampOn = !sEdParams.stampOn; sEdMarkupDirty = true; }
				else if (i == 6) {
					sEdParams.showHist = !sEdParams.showHist;
					if (sEdParams.showHist && sEdHistDirty) edComputeHistogram();
				}
				else if (i == 7) {
					static const char* const kQMsg[3] = {"Preview: 100%", "Preview: 75%", "Preview: 50%"};
					gSave.edPreviewQual = (u8)((gSave.edPreviewQual + 1) % 3);
					saveWrite();
					edRebuildProxyTexture();
					edToast(kQMsg[gSave.edPreviewQual]);
					audio::click(0.45f);
				} else if (i == 8) {
					gSave.edDarkTheme = (u8)(gSave.edDarkTheme ? 0 : 1);
					saveWrite();
					audio::click(0.45f);
				}
				finish();
				return;
			}
		}
		if (in.tx >= L.saveX && in.tx <= L.saveX + L.saveW) { edCommitTextEdit(); sEdSaveModal = true; finish(); return; }
		if (in.tx >= L.exportX && in.tx <= L.exportX + L.exportW) { edCommitTextEdit(); sEdExportModal = true; sEdExpEstDirty = true; finish(); return; }
	}

	float cx, cy, cw, ch, sx, sy, sw, sh;
	edCanvasRect(wx, wy, ww, wh, &cx, &cy, &cw, &ch, &sx, &sy, &sw, &sh);

	// Floating zoom pill clicks
	if (tap && in.tx >= L.zoomX && in.tx <= L.zoomX + L.zoomW && in.ty >= L.zoomY && in.ty <= L.zoomY + L.zoomH) {
		if (in.tx <= L.zoomX + 24.0f) edZoomAt(sEdZoom / 1.25f, cx + cw * 0.5f, cy + ch * 0.5f, wx, wy, ww, wh);
		else if (in.tx >= L.zoomX + L.zoomW - 24.0f) edZoomAt(sEdZoom * 1.25f, cx + cw * 0.5f, cy + ch * 0.5f, wx, wy, ww, wh);
		finish();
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
	if ((in.middleHeld || (in.spaceHeld && in.touching && sEdEditTextIdx < 0)) && !sEdPanning) {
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
		finish();
		return;
	}

	// Canvas interactions (Crop / Markup / Text / Selector Free Transform)
	const bool inCanvas = in.tx >= cx && in.tx <= cx + cw && in.ty >= cy && in.ty <= cy + ch;
	const float u = clampf((in.tx - sx) / fmaxf(1.0f, sw), 0.0f, 1.0f);
	const float v = clampf((in.ty - sy) / fmaxf(1.0f, sh), 0.0f, 1.0f);
	const int imgW = std::max(1, sEdPrevW);
	const int imgH = std::max(1, sEdPrevH);
	const float ppx = u * imgW, ppy = v * imgH;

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
		finish();
		return;
	}

	// Right-click on any MK_TEXT box (or while editing) opens the theme-matched context menu
	if (in.rightDown && inCanvas && sEdTool == PT_MARKUP && !sEdCompareHeld) {
		const float rpu = clampf((in.rx - sx) / fmaxf(1.0f, sw), 0.0f, 1.0f) * imgW;
		const float rpv = clampf((in.ry - sy) / fmaxf(1.0f, sh), 0.0f, 1.0f) * imgH;
		int rHit = -1;
		for (int i = (int)sEdStrokes.size() - 1; i >= 0; i--) {
			if (sEdStrokes[i].kind == MK_TEXT && edStrokeHit(sEdStrokes[i], imgW, imgH, rpu, rpv, 8.0f)) { rHit = i; break; }
		}
		if (rHit >= 0) {
			if (sEdEditTextIdx != rHit) {
				edCommitTextEdit();
				for (int i = (int)sEdStrokes.size() - 1; i >= 0; i--) {
					if (sEdStrokes[i].kind == MK_TEXT && edStrokeHit(sEdStrokes[i], imgW, imgH, rpu, rpv, 8.0f)) { rHit = i; break; }
				}
				if (rHit >= 0 && rHit < (int)sEdStrokes.size()) edStartTextEdit(rHit, false);
			}
			sEdTextCtxOpen = true;
			sEdTextCtxX = (float)in.rx;
			sEdTextCtxY = (float)in.ry;
			finish();
			return;
		}
	}

	// Active text-box pointer caret placement & drag selection
	if (sEdTool == PT_MARKUP && sEdEditTextIdx >= 0 && sEdEditTextIdx < (int)sEdStrokes.size()) {
		const auto& st = sEdStrokes[sEdEditTextIdx];
		if (st.kind == MK_TEXT && !st.pts.empty()) {
			const float pxH = fmaxf(10.0f, st.size * 1.4f * ((float)imgW / 1000.0f));
			const float tcx = (st.pts[0].u + st.offU) * imgW;
			const float tcy = (st.pts[0].v + st.offV) * imgH;
			const float cs = cosf(-st.rot), sn = sinf(-st.rot);
			auto localXAt = [&](float px, float py) {
				const float dx = px - tcx, dy = py - tcy;
				const float lx = dx * cs - dy * sn;
				return fabsf(st.scaleX) > 0.05f ? (lx / st.scaleX) : lx;
			};
			if (tap && inCanvas && edStrokeHit(st, imgW, imgH, ppx, ppy, 8.0f)) {
				const int idx = edSansCharIndexAtX(st.text.c_str(), pxH, localXAt(ppx, ppy));
				sEdTextCaret = idx;
				if (!in.shiftHeld) sEdTextSelAnchor = idx;
				sEdTextSelecting = true;
				sEdCaretBlinkT = 0.0f;
				finish();
				return;
			}
			if (sEdTextSelecting) {
				if (in.touching) {
					sEdTextCaret = edSansCharIndexAtX(st.text.c_str(), pxH, localXAt(ppx, ppy));
					sEdCaretBlinkT = 0.0f;
				} else {
					sEdTextSelecting = false;
				}
				finish();
				return;
			}
		}
	}

	// Markup Text tool: click existing text box to re-edit, or click canvas to create a new Sans Serif text box
	if (sEdTool == PT_MARKUP && sEdMarkupKind == MK_TEXT && inCanvas && tap) {
		int hitIdx = -1;
		for (int i = (int)sEdStrokes.size() - 1; i >= 0; i--) {
			if (sEdStrokes[i].kind == MK_TEXT && edStrokeHit(sEdStrokes[i], imgW, imgH, ppx, ppy, 6.0f)) {
				hitIdx = i;
				break;
			}
		}
		if (hitIdx >= 0) {
			if (sEdEditTextIdx != hitIdx) {
				edCommitTextEdit();
				for (int i = (int)sEdStrokes.size() - 1; i >= 0; i--) {
					if (sEdStrokes[i].kind == MK_TEXT && edStrokeHit(sEdStrokes[i], imgW, imgH, ppx, ppy, 6.0f)) { hitIdx = i; break; }
				}
				if (hitIdx >= 0 && hitIdx < (int)sEdStrokes.size()) edStartTextEdit(hitIdx, false);
			}
		} else {
			edCommitTextEdit();
			edPushUndo();
			MarkupStroke st;
			st.kind = MK_TEXT;
			st.colorIdx = sEdColorIdx;
			st.size = fmaxf(12.0f, sEdBrushSize);
			st.pts.push_back({u, v});
			sEdStrokes.push_back(st);
			edStartTextEdit((int)sEdStrokes.size() - 1, false);
			sEdMarkupDirty = true;
		}
		finish();
		return;
	}

	// Markup Selector & Free Transform tool (proportional corner scale by default, Shift = free, edge handles = 1-axis)
	if (sEdTool == PT_MARKUP && sEdMarkupKind == MK_SELECT) {
		if (tap && inCanvas) {
			// If clicking outside an active text box, commit text editing first
			if (sEdEditTextIdx >= 0) {
				edCommitTextEdit();
				edRecomputeSelGroup(imgW, imgH);
			}
			// Check double-click on a MK_TEXT item to enter text editing mode immediately
			int dblTextHit = -1;
			for (int i = (int)sEdStrokes.size() - 1; i >= 0; i--) {
				if (sEdStrokes[i].kind == MK_TEXT && edStrokeHit(sEdStrokes[i], imgW, imgH, ppx, ppy, 6.0f)) { dblTextHit = i; break; }
			}
			const bool isDbl = (dblTextHit >= 0 && dblTextHit == sEdLastClickHit &&
			                    (sTime - sEdLastClickT) < 0.38f &&
			                    hypotf((float)in.tx - sEdLastClickX, (float)in.ty - sEdLastClickY) < 10.0f);
			sEdLastClickT = sTime;
			sEdLastClickX = (float)in.tx;
			sEdLastClickY = (float)in.ty;
			sEdLastClickHit = dblTextHit;
			if (isDbl) {
				edStartTextEdit(dblTextHit, false);
				finish();
				return;
			}

			int started = 0;
			// 1) Check active Free Transform gizmo handles first
			if (!sEdSelIds.empty()) {
				float gx[4], gy[4], rx, ry, pivX, pivY;
				edSelCornersScreen(sx, sy, sw, sh, imgW, imgH, gx, gy, &rx, &ry, &pivX, &pivY);
				if (hypotf(in.tx - rx, in.ty - ry) <= 10.0f) {
					started = 2;  // rotate
					sEdSelDragStartAng = atan2f(in.ty - pivY, in.tx - pivX);
					sEdSelOrigRot = sEdSelRot;
				} else {
					for (int i = 0; i < 4; i++) {
						if (hypotf(in.tx - gx[i], in.ty - gy[i]) <= 10.0f) {
							started = 3 + i;  // corner scale TL(3)/TR(4)/BL(5)/BR(6)
							break;
						}
					}
				}
				const bool isSingleText = (sEdSelIds.size() == 1 && sEdStrokes[sEdSelIds[0]].kind == MK_TEXT);
				if (!started && !isSingleText) {
					float ex[4], ey[4];
					edSelEdgesScreen(gx, gy, ex, ey);
					for (int i = 0; i < 4; i++) {
						if (hypotf(in.tx - ex[i], in.ty - ey[i]) <= 8.5f) {
							started = 8 + i;  // edge midpoint T(8)/R(9)/B(10)/L(11)
							break;
						}
					}
				}
				if (!started) {
					const float dx = in.tx - pivX, dy = in.ty - pivY;
					const float cs = cosf(-sEdSelRot), sn = sinf(-sEdSelRot);
					const float lx = dx * cs - dy * sn;
					const float ly = dx * sn + dy * cs;
					const float bhw = sEdSelHW * (sw / imgW);
					const float bhh = sEdSelHH * (sh / imgH);
					if (fabsf(lx) <= bhw && fabsf(ly) <= bhh) started = 1;
				}
			}
			// 2) Otherwise hit-test strokes (topmost first) with connected brush-stroke BFS
			if (!started) {
				int hit = -1;
				for (int i = (int)sEdStrokes.size() - 1; i >= 0; i--) {
					if (edStrokeHit(sEdStrokes[i], imgW, imgH, ppx, ppy, 6.0f)) { hit = i; break; }
				}
				if (hit >= 0) {
					std::vector<int> grp;
					edCollectConnectedGroup(hit, imgW, imgH, &grp);
					if (in.shiftHeld) {
						bool allIn = true;
						for (int id : grp) if (std::find(sEdSelIds.begin(), sEdSelIds.end(), id) == sEdSelIds.end()) allIn = false;
						if (allIn) {
							for (int id : grp) sEdSelIds.erase(std::remove(sEdSelIds.begin(), sEdSelIds.end(), id), sEdSelIds.end());
						} else {
							for (int id : grp) if (std::find(sEdSelIds.begin(), sEdSelIds.end(), id) == sEdSelIds.end()) sEdSelIds.push_back(id);
						}
					} else {
						sEdSelIds = grp;
					}
					edRecomputeSelGroup(imgW, imgH);
					if (!sEdSelIds.empty()) started = 1;
				} else {
					if (!in.shiftHeld) sEdSelIds.clear();
					started = 7;  // marquee drag
					sEdMarqX0 = sEdMarqX1 = (float)in.tx;
					sEdMarqY0 = sEdMarqY1 = (float)in.ty;
				}
			}
			sEdSelDrag = started;
			sEdSelDragStartX = ppx;
			sEdSelDragStartY = ppy;
			sEdSelOrigStrokes = sEdStrokes;
			sEdSelUndoPending = (started >= 1 && started != 7);
			if (started >= 1 && started != 7) {
				sEdLiveBaked = false;
				sEdMarkupDirty = true;
			}
			edRecomputeSelGroup(imgW, imgH);
			if (started >= 1 && started != 7) {
				sEdSelOrigPivX = sEdSelPivotX;
				sEdSelOrigPivY = sEdSelPivotY;
				sEdSelOrigHW = sEdSelHW;
				sEdSelOrigHH = sEdSelHH;
				sEdSelOrigRot = sEdSelRot;
				// Anchor opposite corner/edge in local & world image-pixel space
				float aLX = 0.0f, aLY = 0.0f;
				if (started == 3) { aLX = sEdSelOrigHW; aLY = sEdSelOrigHH; }         // TL drag -> anchor BR
				else if (started == 4) { aLX = -sEdSelOrigHW; aLY = sEdSelOrigHH; }   // TR drag -> anchor BL
				else if (started == 5) { aLX = sEdSelOrigHW; aLY = -sEdSelOrigHH; }   // BL drag -> anchor TR
				else if (started == 6) { aLX = -sEdSelOrigHW; aLY = -sEdSelOrigHH; }  // BR drag -> anchor TL
				else if (started == 8) { aLX = 0.0f; aLY = sEdSelOrigHH; }            // Top edge -> anchor Bottom
				else if (started == 9) { aLX = -sEdSelOrigHW; aLY = 0.0f; }           // Right edge -> anchor Left
				else if (started == 10) { aLX = 0.0f; aLY = -sEdSelOrigHH; }          // Bottom edge -> anchor Top
				else if (started == 11) { aLX = sEdSelOrigHW; aLY = 0.0f; }           // Left edge -> anchor Right
				sEdSelAnchorLX = aLX;
				sEdSelAnchorLY = aLY;
				const float rcs = cosf(sEdSelOrigRot), rsn = sinf(sEdSelOrigRot);
				sEdSelAnchorWX = sEdSelOrigPivX + aLX * rcs - aLY * rsn;
				sEdSelAnchorWY = sEdSelOrigPivY + aLX * rsn + aLY * rcs;
				const float dcs = cosf(-sEdSelOrigRot), dsn = sinf(-sEdSelOrigRot);
				const float sdX = ppx - sEdSelOrigPivX, sdY = ppy - sEdSelOrigPivY;
				sEdSelStartLX = sdX * dcs - sdY * dsn;
				sEdSelStartLY = sdX * dsn + sdY * dcs;
			}
		}
		if (sEdSelDrag > 0) {
			if (in.touching) {
				if (sEdSelDrag == 7) {
					sEdMarqX1 = (float)in.tx;
					sEdMarqY1 = (float)in.ty;
				} else if (!sEdSelIds.empty()) {
					if (sEdSelUndoPending) { edPushUndo(); sEdSelUndoPending = false; }
					if (sEdSelDrag == 1) {
						const float du = (ppx - sEdSelDragStartX) / (float)imgW;
						const float dv = (ppy - sEdSelDragStartY) / (float)imgH;
						for (int id : sEdSelIds) {
							sEdStrokes[id].offU = sEdSelOrigStrokes[id].offU + du;
							sEdStrokes[id].offV = sEdSelOrigStrokes[id].offV + dv;
						}
						sEdSelPivotX = sEdSelOrigPivX + (ppx - sEdSelDragStartX);
						sEdSelPivotY = sEdSelOrigPivY + (ppy - sEdSelDragStartY);
					} else if (sEdSelDrag == 2) {
						const float pivX = sEdSelOrigPivX, pivY = sEdSelOrigPivY;
						const float ang = atan2f((in.ty - (sy + pivY * (sh / imgH))), (in.tx - (sx + pivX * (sw / imgW))));
						const float dAng = ang - sEdSelDragStartAng;
						const float cs = cosf(dAng), sn = sinf(dAng);
						for (int id : sEdSelIds) {
							const auto& o = sEdSelOrigStrokes[id];
							float bcx, bcy;
							edStrokeBaseCenter(o, imgW, imgH, &bcx, &bcy);
							const float ocx = bcx + o.offU * imgW;
							const float ocy = bcy + o.offV * imgH;
							const float rx = ocx - pivX, ry = ocy - pivY;
							const float ncx = pivX + rx * cs - ry * sn;
							const float ncy = pivY + rx * sn + ry * cs;
							sEdStrokes[id].offU = (ncx - bcx) / (float)imgW;
							sEdStrokes[id].offV = (ncy - bcy) / (float)imgH;
							sEdStrokes[id].rot = o.rot + dAng;
						}
						sEdSelRot = sEdSelOrigRot + dAng;
					} else if ((sEdSelDrag >= 3 && sEdSelDrag <= 6) || (sEdSelDrag >= 8 && sEdSelDrag <= 11)) {
						// Scale anchored from opposite corner/edge in group local rotated frame
						const float cs = cosf(-sEdSelOrigRot), sn = sinf(-sEdSelOrigRot);
						const float cdX = ppx - sEdSelOrigPivX, cdY = ppy - sEdSelOrigPivY;
						const float curLX = cdX * cs - cdY * sn, curLY = cdX * sn + cdY * cs;
						const float diagX = sEdSelStartLX - sEdSelAnchorLX;
						const float diagY = sEdSelStartLY - sEdSelAnchorLY;
						const float curVX = curLX - sEdSelAnchorLX;
						const float curVY = curLY - sEdSelAnchorLY;
						float kx = 1.0f, ky = 1.0f;
						if (sEdSelDrag >= 3 && sEdSelDrag <= 6) {
							if (!in.shiftHeld) {
								// Default: crisp proportional uniform scaling anchored at opposite corner
								const float diagLen2 = diagX * diagX + diagY * diagY;
								float u = diagLen2 > 1.0f ? (curVX * diagX + curVY * diagY) / diagLen2 : 1.0f;
								u = clampf(u, 0.15f, 6.0f);
								kx = ky = u;
							} else {
								// Hold Shift to stretch freely
								kx = clampf(fabsf(diagX) > 4.0f ? (curVX / diagX) : 1.0f, 0.15f, 6.0f);
								ky = clampf(fabsf(diagY) > 4.0f ? (curVY / diagY) : 1.0f, 0.15f, 6.0f);
							}
						} else if (sEdSelDrag == 8 || sEdSelDrag == 10) {
							ky = clampf(fabsf(diagY) > 4.0f ? (curVY / diagY) : 1.0f, 0.15f, 6.0f);
						} else {
							kx = clampf(fabsf(diagX) > 4.0f ? (curVX / diagX) : 1.0f, 0.15f, 6.0f);
						}
						const float rcs = cosf(sEdSelOrigRot), rsn = sinf(sEdSelOrigRot);
						for (int id : sEdSelIds) {
							const auto& o = sEdSelOrigStrokes[id];
							float bcx, bcy;
							edStrokeBaseCenter(o, imgW, imgH, &bcx, &bcy);
							const float dx = (bcx + o.offU * imgW) - sEdSelAnchorWX;
							const float dy = (bcy + o.offV * imgH) - sEdSelAnchorWY;
							const float lx = (dx * cs - dy * sn) * kx;
							const float ly = (dx * sn + dy * cs) * ky;
							const float ncx = sEdSelAnchorWX + lx * rcs - ly * rsn;
							const float ncy = sEdSelAnchorWY + lx * rsn + ly * rcs;
							sEdStrokes[id].offU = (ncx - bcx) / (float)imgW;
							sEdStrokes[id].offV = (ncy - bcy) / (float)imgH;
							sEdStrokes[id].scaleX = clampf(o.scaleX * kx, 0.15f, 6.0f);
							sEdStrokes[id].scaleY = clampf(o.scaleY * ky, 0.15f, 6.0f);
						}
						// Live-updating gizmo bounding box so handles hug the item continuously while dragging
						const float nPivLX = -sEdSelAnchorLX * kx;
						const float nPivLY = -sEdSelAnchorLY * ky;
						sEdSelPivotX = sEdSelAnchorWX + nPivLX * rcs - nPivLY * rsn;
						sEdSelPivotY = sEdSelAnchorWY + nPivLX * rsn + nPivLY * rcs;
						sEdSelHW = fmaxf(8.0f, sEdSelOrigHW * kx);
						sEdSelHH = fmaxf(8.0f, sEdSelOrigHH * ky);
					}
					if (!sEdLiveBaked) sEdMarkupDirty = true;
					sEdExpEstDirty = true;
				}
			} else {
				const bool wasTransform = (sEdSelDrag >= 1 && sEdSelDrag != 7);
				if (sEdSelDrag == 7) {
					const float x0 = clampf((fminf(sEdMarqX0, sEdMarqX1) - sx) / fmaxf(1.0f, sw), 0.0f, 1.0f) * imgW;
					const float x1 = clampf((fmaxf(sEdMarqX0, sEdMarqX1) - sx) / fmaxf(1.0f, sw), 0.0f, 1.0f) * imgW;
					const float y0 = clampf((fminf(sEdMarqY0, sEdMarqY1) - sy) / fmaxf(1.0f, sh), 0.0f, 1.0f) * imgH;
					const float y1 = clampf((fmaxf(sEdMarqY0, sEdMarqY1) - sy) / fmaxf(1.0f, sh), 0.0f, 1.0f) * imgH;
					if (x1 - x0 > 3.0f || y1 - y0 > 3.0f) {
						for (int i = 0; i < (int)sEdStrokes.size(); i++) {
							if (sEdStrokes[i].kind == MK_ERASER) continue;
							float ax0, ay0, ax1, ay1;
							edStrokeAABB(sEdStrokes[i], imgW, imgH, &ax0, &ay0, &ax1, &ay1);
							if (!(ax1 < x0 || ax0 > x1 || ay1 < y0 || ay0 > y1)) {
								if (std::find(sEdSelIds.begin(), sEdSelIds.end(), i) == sEdSelIds.end()) sEdSelIds.push_back(i);
							}
						}
					}
				}
				sEdSelDrag = 0;
				if (wasTransform) {
					sEdLiveBaked = false;
					sEdMarkupDirty = true;
				}
				edRecomputeSelGroup(imgW, imgH);
			}
			finish();
			return;
		}
	}

	// Real carve/split Eraser (never pushes MK_ERASER mask strokes; skips MK_TEXT)
	if (sEdTool == PT_MARKUP && sEdMarkupKind == MK_ERASER) {
		const float eraseRad = std::max(2.0f, sEdBrushSize * 0.6f * ((float)imgW / 1000.0f));
		if (tap && inCanvas) {
			sEdErasing = true;
			sEdEraseUndoPending = true;
			sEdEraseLastX = ppx;
			sEdEraseLastY = ppy;
			edApplyEraserAt(ppx, ppy, eraseRad, imgW, imgH);
			finish();
			return;
		}
		if (sEdErasing) {
			if (in.touching) {
				edApplyEraserSeg(sEdEraseLastX, sEdEraseLastY, ppx, ppy, eraseRad, imgW, imgH);
				sEdEraseLastX = ppx;
				sEdEraseLastY = ppy;
			} else {
				sEdErasing = false;
				sEdEraseUndoPending = false;
			}
			finish();
			return;
		}
	}

	if (sEdTool == PT_MARKUP && sEdMarkupKind != MK_TEXT && sEdMarkupKind != MK_SELECT && sEdMarkupKind != MK_ERASER && inCanvas) {
		if (tap) {
			edPushUndo();
			MarkupStroke st;
			st.kind = (sEdMarkupKind == MK_PENCIL && in.shiftHeld) ? MK_LINE : sEdMarkupKind;
			st.colorIdx = sEdColorIdx;
			st.size = sEdBrushSize;
			st.pts.push_back({u, v});
			sEdStrokes.push_back(st);
			sEdDrawingStroke = true;
			sEdLiveBaked = false;
			sEdMarkupDirty = true;
		}
	}
	if (sEdDrawingStroke) {
		if (in.touching && !sEdStrokes.empty()) {
			auto& st = sEdStrokes.back();
			if (st.kind == MK_PENCIL || st.kind == MK_HIGHLIGHT) {
				const auto& lp = st.pts.back();
				const float minStep = fmaxf(0.002f, sEdBrushSize * 0.00018f);
				if (fabsf(lp.u - u) + fabsf(lp.v - v) > minStep) {
					st.pts.push_back({u, v});
					if (!sEdLiveBaked) sEdMarkupDirty = true;
				}
			} else {
				if (st.pts.size() == 1) st.pts.push_back({u, v});
				else st.pts.back() = {u, v};
				if (!sEdLiveBaked) sEdMarkupDirty = true;
			}
		} else {
			sEdDrawingStroke = false;
			sEdLiveBaked = false;
			sEdMarkupDirty = true;
			sEdExpEstDirty = true;
		}
		finish();
		return;
	}

	// Sidebar interactions (exact match to EdLayout)
	const float x0 = L.innerX, iw = L.innerW;
	if (sEdTool == PT_CROP && tap && in.tx >= L.sideX) {
		const float c1y = L.sideY + 32.0f, c1h = 74.0f;
		const float bw = (iw - 28.0f) / 3.0f;
		for (int i = 0; i < 5; i++) {
			const float bx = x0 + 9.0f + (i % 3) * (bw + 5.0f), by = c1y + 21.0f + (i / 3) * 26.0f;
			if (in.tx >= bx && in.tx <= bx + bw && in.ty >= by && in.ty <= by + 21.0f) { edApplyAspectPreset(i); finish(); return; }
		}
		const float c2y = c1y + c1h + 10.0f;
		const float hw = (iw - 23.0f) * 0.5f;
		if (in.ty >= c2y + 21.0f && in.ty <= c2y + 43.0f) {
			if (in.tx < x0 + 11.5f + hw) { edPushUndo(); sEdParams.rot90 = (sEdParams.rot90 + 1) & 3; sEdBaseDirty = true; }
			else { edPushUndo(); sEdParams.flipH = !sEdParams.flipH; sEdBaseDirty = true; }
			sEdExpEstDirty = true;
		} else if (in.ty >= c2y + 47.0f && in.ty <= c2y + 69.0f) {
			if (in.tx < x0 + 11.5f + hw) { edPushUndo(); sEdParams.flipV = !sEdParams.flipV; sEdBaseDirty = true; }
			else { edPushUndo(); sEdParams.cx0 = 0; sEdParams.cy0 = 0; sEdParams.cx1 = 1; sEdParams.cy1 = 1; sEdAspect = 0; sEdBaseDirty = true; }
			sEdExpEstDirty = true;
		}
	} else if (sEdTool == PT_MARKUP && in.tx >= L.sideX) {
		const float c1y = L.sideY + 28.0f, c1h = 114.0f;
		const float c2y = c1y + c1h + 8.0f;
		if (tap) {
			static const int kMkOrder[8] = {MK_SELECT, MK_TEXT, MK_PENCIL, MK_HIGHLIGHT, MK_ERASER, MK_LINE, MK_ARROW, MK_BOX};
			const float bw = (iw - 23.0f) * 0.5f;
			for (int i = 0; i < 8; i++) {
				const float bx = x0 + 9.0f + (i & 1) * (bw + 5.0f), by = c1y + 19.0f + (i >> 1) * 23.0f;
				if (in.tx >= bx && in.tx <= bx + bw && in.ty >= by && in.ty <= by + 20.0f) {
					if (kMkOrder[i] != MK_TEXT) edCommitTextEdit();
					sEdMarkupKind = kMkOrder[i];
					if (sEdMarkupKind == MK_SELECT) edRecomputeSelGroup(imgW, imgH);
					audio::click(0.45f);
					finish();
					return;
				}
			}
			for (int i = 0; i < 4; i++) {
				const float scx = x0 + 19.0f + i * 26.0f, scy = c2y + 29.0f;
				if (fabsf(in.tx - scx) <= 11.0f && fabsf(in.ty - scy) <= 11.0f) {
					sEdColorIdx = i;
					if (sEdEditTextIdx >= 0 && sEdEditTextIdx < (int)sEdStrokes.size()) {
						if (sEdTextEditUndoPending) { edPushUndo(); sEdTextEditUndoPending = false; }
						sEdStrokes[sEdEditTextIdx].colorIdx = i;
						if (!sEdLiveBaked) sEdMarkupDirty = true;
					} else if (sEdMarkupKind == MK_SELECT && !sEdSelIds.empty()) {
						edPushUndo();
						for (int id : sEdSelIds) sEdStrokes[id].colorIdx = i;
						sEdMarkupDirty = true;
					}
					finish();
					return;
				}
			}
			if (in.ty >= L.sideY + L.sideH - 32.0f && in.ty <= L.sideY + L.sideH - 10.0f && !sEdStrokes.empty()) {
				edCommitTextEdit();
				edPushUndo();
				sEdStrokes.clear();
				sEdSelIds.clear();
				sEdMarkupDirty = true;
				sEdExpEstDirty = true;
				finish();
				return;
			}
		}
		if (in.touching && in.ty >= c2y + 56.0f && in.ty <= c2y + 76.0f) {
			const float nsz = 2.0f + clampf((in.tx - (x0 + 9.0f)) / (iw - 18.0f), 0.0f, 1.0f) * 28.0f;
			if (fabsf(nsz - sEdBrushSize) > 0.05f) {
				sEdBrushSize = nsz;
				if (sEdEditTextIdx >= 0 && sEdEditTextIdx < (int)sEdStrokes.size()) {
					if (sEdTextEditUndoPending) { edPushUndo(); sEdTextEditUndoPending = false; }
					sEdStrokes[sEdEditTextIdx].size = fmaxf(12.0f, nsz);
					if (!sEdLiveBaked) sEdMarkupDirty = true;
				}
			}
		}
	} else if (sEdTool == PT_FILTERS && tap && in.tx >= L.sideX) {
		const float c1y = L.sideY + 32.0f;
		const float bw = (iw - 23.0f) * 0.5f;
		for (int i = 0; i < 11; i++) {
			const float bx = x0 + 9.0f + (i & 1) * (bw + 5.0f), by = c1y + 21.0f + (i >> 1) * 24.5f;
			if (in.tx >= bx && in.tx <= bx + bw && in.ty >= by && in.ty <= by + 20.5f) {
				edPushUndo();
				sEdParams.filterId = i;
				sEdBaseDirty = true;
				sEdExpEstDirty = true;
				audio::click(0.45f);
				finish();
				return;
			}
		}
	} else if (sEdTool == PT_COLOR) {
		const float listTop = L.sideY + 32.0f, listH = L.sideH - 72.0f;
		if (tap && in.tx >= L.sideX && in.ty >= L.sideY + L.sideH - 32.0f && in.ty <= L.sideY + L.sideH - 10.0f) { edResetAll(); finish(); return; }
		if (tap && in.tx >= L.sideX && in.ty >= listTop && in.ty <= listTop + listH) {
			const int idx = (int)((in.ty - (listTop + 8.0f) + sEdColorScroll) / 28.0f);
			if (idx >= 0 && idx < 12) {
				if (idx == sEdLastSliderIdx && (sTime - sEdLastSliderClickT) < 0.35f) {
					edPushUndo();
					sEdParams.sliders[idx] = 0.0f;
					sEdBaseDirty = true;
					sEdExpEstDirty = true;
					sEdLastSliderIdx = -1;
					finish();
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
			sEdBaseDirty = true;
			sEdExpEstDirty = true;
		}
		if (release) sEdActiveSlider = -1;
	}
	finish();
}
#endif
