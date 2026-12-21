// Desktop-exclusive (Windows & Linux) self-contained image I/O for Photo Editor & Gallery.
// Supports PNG (8-bit SDR & 16-bit HDR w/ cICP), baseline JPEG, lossless VP8L WebP, and native OS Save dialog.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <vector>

namespace photo_io {

struct ImageRGBA16 {
	int w = 0;
	int h = 0;
	std::vector<uint16_t> px;  // 4 * w * h interleaved RGBA, 0..65535
};

enum ExportFormat {
	FMT_PNG = 0,
	FMT_JPEG = 1,
	FMT_WEBP = 2,
};

struct ExportOpts {
	ExportFormat fmt = FMT_PNG;
	bool hdr16 = false;     // true locks output to 16-bit PNG with cICP HDR metadata
	int outW = 0;           // 0 = keep image width
	int outH = 0;           // 0 = keep image height
	int compression = 35;   // 0..100 (higher = smaller file, stronger compression)
};

// Loads PNG (8-bit or 16-bit preserving full precision), baseline JPEG, or VP8L WebP.
bool loadImage(const char* path, ImageRGBA16* out);

// Resizes with bilinear filtering (returns copy if dimensions match).
ImageRGBA16 resizeBilinear(const ImageRGBA16& src, int dstW, int dstH);

// Encodes image to memory or writes directly to disk according to opts.
bool encodeToMemory(const ImageRGBA16& img, const ExportOpts& opts, std::vector<uint8_t>* outBytes);
bool saveImage(const char* path, const ImageRGBA16& img, const ExportOpts& opts);

// Returns an exact or fast-sampled byte estimate for the export modal readout.
size_t estimateExportSize(const ImageRGBA16& img, const ExportOpts& opts);

// Helper: enforces HDR 16-bit => PNG lock.
inline ExportFormat effectiveFormat(ExportFormat requested, bool hdr16) {
	return hdr16 ? FMT_PNG : requested;
}

// Helper: returns extension including dot (".png", ".jpg", ".webp").
const char* formatExt(ExportFormat fmt);

// Native OS Save File dialog (SDL_ShowSaveFileDialog).
void showSaveDialog(const char* defaultName, ExportFormat fmt);
// Returns true once the dialog finishes; sets *cancelled=true if user closed/cancelled.
bool pollSaveDialog(char* outPath, int cap, bool* cancelled);
bool saveDialogOpen();

// Preview texture management (keeps SDL headers out of source/photo_editor.inc).
void* createPreviewTex(int w, int h);
void updatePreviewTex(void* tex, const uint8_t* rgba, int w, int h);
void destroyPreviewTex(void* tex);

}  // namespace photo_io
