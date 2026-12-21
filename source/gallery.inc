// Desktop-exclusive (Windows & Linux) Records -> Gallery screen. Included by source/main.cpp under #if PORT_GALLERY.
#if PORT_GALLERY
#include "gallery_port.h"

static void openPhotoEditor(const char* path);

static constexpr int kGalMaxItems = 256;
static gallery::Item sGalItems[kGalMaxItems];
static int sGalCount = 0;
static int sGalFocus = 0;
static int sGalAnchor = 0;
static bool sGalSel[kGalMaxItems];
static float sGalScroll = 0.0f;
static float sGalHoldT = 0.0f;
static int sGalHoldIdx = -1;
static int sGalHoldX = 0, sGalHoldY = 0;
static bool sGalWasTouch = false;

static bool sGalViewing = false;
static int sGalViewIdx = 0;
static int sGalPrevIdx = 0;
static float sGalSlideT = 0.0f;   // -1..1 -> 0 smooth horizontal slide
static float sGalSlideDir = 1.0f; // +1 moving right, -1 moving left
static bool sGalZoomed = false;
static float sGalZoomAmt = 1.0f;
static float sGalZoomU = 0.5f, sGalZoomV = 0.5f;
static bool sGalViewDown = false, sGalViewMoved = false;
static int sGalViewDownX = 0, sGalViewDownY = 0;
static float sGalViewStartU = 0.5f, sGalViewStartV = 0.5f;

static void galPanViewer(float dx, float dy, float dw, float dh) {
	const float z = fmaxf(1.01f, sGalZoomAmt);
	const float hw = 0.5f / z, hh = 0.5f / z;
	sGalZoomU = clampf(sGalViewStartU - dx / fmaxf(1.0f, dw * z), hw, 1.0f - hw);
	sGalZoomV = clampf(sGalViewStartV - dy / fmaxf(1.0f, dh * z), hh, 1.0f - hh);
}

static bool sGalMenuOpen = false;
static float sGalMenuX = 0.0f, sGalMenuY = 0.0f;
static int sGalMenuTarget = -1;

static bool sGalRenaming = false;
static bool sGalRenameBatch = false;
static char sGalRenameBuf[128];

static bool sGalConfirmDel = false;
static char sGalToast[128];
static float sGalToastT = 0.0f;

static void galToast(const char* msg) {
	snprintf(sGalToast, sizeof sGalToast, "%s", msg ? msg : "");
	sGalToastT = 2.4f;
}

static void galClearSelection() {
	for (int i = 0; i < kGalMaxItems; i++) sGalSel[i] = false;
}

static int galSelectedCount() {
	int n = 0;
	for (int i = 0; i < sGalCount; i++)
		if (sGalSel[i]) n++;
	return n;
}

static int galCollectSelected(const char** outPaths, int cap) {
	int n = 0;
	for (int i = 0; i < sGalCount && n < cap; i++)
		if (sGalSel[i]) outPaths[n++] = sGalItems[i].path;
	if (n == 0 && sGalFocus >= 0 && sGalFocus < sGalCount && cap > 0) outPaths[n++] = sGalItems[sGalFocus].path;
	return n;
}

static bool galMenuItemEnabled(int row, int selCount) {
	// View (0) and Edit (3) are greyed out when 2 or more screenshots are selected.
	if ((row == 0 || row == 3) && selCount >= 2) return false;
	return sGalCount > 0;
}

static void galApplySelect(int idx, bool ctrl, bool shift) {
	if (idx < 0 || idx >= sGalCount) return;
	if (shift) {
		if (!ctrl) galClearSelection();
		const int a = sGalAnchor < idx ? sGalAnchor : idx;
		const int b = sGalAnchor > idx ? sGalAnchor : idx;
		for (int i = a; i <= b; i++) sGalSel[i] = true;
	} else if (ctrl) {
		sGalSel[idx] = !sGalSel[idx];
		sGalAnchor = idx;
	} else {
		galClearSelection();
		sGalSel[idx] = true;
		sGalAnchor = idx;
	}
	sGalFocus = idx;
}

static void galRescan(const char* keepPath = nullptr) {
	gallery::clearThumbs();
	sGalCount = gallery::scan(sGalItems, kGalMaxItems);
	galClearSelection();
	if (sGalCount <= 0) {
		sGalFocus = sGalAnchor = 0;
		sGalViewing = false;
		sGalMenuOpen = false;
		sGalConfirmDel = false;
		return;
	}
	int found = 0;
	if (keepPath && keepPath[0]) {
		for (int i = 0; i < sGalCount; i++) {
			if (strcmp(sGalItems[i].path, keepPath) == 0) {
				found = i;
				break;
			}
		}
	} else if (sGalFocus >= 0 && sGalFocus < sGalCount) {
		found = sGalFocus;
	}
	sGalFocus = sGalAnchor = found;
	sGalSel[found] = true;
	if (sGalViewIdx >= sGalCount) sGalViewIdx = sGalCount - 1;
	if (sGalPrevIdx >= sGalCount) sGalPrevIdx = sGalViewIdx;
}

static void openGallery() {
	sGalViewing = false;
	sGalZoomed = false;
	sGalZoomAmt = 1.0f;
	sGalViewDown = sGalViewMoved = false;
	sGalMenuOpen = false;
	sGalRenaming = false;
	sGalConfirmDel = false;
	sGalScroll = 0.0f;
	sGalHoldT = 0.0f;
	sGalHoldIdx = -1;
	sGalToastT = 0.0f;
	galRescan();
	goTo(SCREEN_GALLERY, 1);
}

static void galStepViewer(int dir) {
	if (sGalCount <= 1) return;
	sGalPrevIdx = sGalViewIdx;
	sGalViewIdx = (sGalViewIdx + dir + sGalCount) % sGalCount;
	sGalFocus = sGalViewIdx;
	galClearSelection();
	sGalSel[sGalViewIdx] = true;
	sGalAnchor = sGalViewIdx;
	sGalSlideDir = dir >= 0 ? 1.0f : -1.0f;
	sGalSlideT = 1.0f;
	sGalZoomed = false;
	sGalZoomU = sGalZoomV = 0.5f;
	sGalViewDown = sGalViewMoved = false;
	audio::click(0.55f);
}

static void galOpenViewer(int idx) {
	if (idx < 0 || idx >= sGalCount) return;
	sGalViewIdx = sGalPrevIdx = idx;
	sGalFocus = idx;
	sGalSlideT = 0.0f;
	sGalZoomed = false;
	sGalZoomAmt = 1.0f;
	sGalZoomU = sGalZoomV = 0.5f;
	sGalViewDown = sGalViewMoved = false;
	sGalMenuOpen = false;
	sGalViewing = true;
	audio::click(0.75f);
}

static void galFormatSize(unsigned long long bytes, char* out, size_t cap) {
	if (bytes >= 1024ull * 1024ull) snprintf(out, cap, "%.1f MB", bytes / (1024.0 * 1024.0));
	else if (bytes >= 1024ull) snprintf(out, cap, "%llu KB", bytes / 1024ull);
	else snprintf(out, cap, "%llu B", bytes);
}

static void galFitRect(int srcW, int srcH, float bx, float by, float bw, float bh, float* ox, float* oy, float* ow, float* oh) {
	if (srcW <= 0 || srcH <= 0 || bw <= 0 || bh <= 0) {
		*ox = bx;
		*oy = by;
		*ow = bw;
		*oh = bh;
		return;
	}
	const float sa = (float)srcW / (float)srcH;
	const float ba = bw / bh;
	if (sa > ba) {
		*ow = bw;
		*oh = bw / sa;
	} else {
		*oh = bh;
		*ow = bh * sa;
	}
	*ox = bx + (bw - *ow) * 0.5f;
	*oy = by + (bh - *oh) * 0.5f;
}

static constexpr int kGalCols = 3;
static constexpr float kGalPadX = 10.0f, kGalStartY = 46.0f, kGalCellW = 96.0f, kGalCellH = 62.0f, kGalGapX = 6.0f, kGalGapY = 6.0f;

static int galGridHit(float x, float y) {
	if (y < 42.0f || y > 228.0f) return -1;
	for (int i = 0; i < sGalCount; i++) {
		const int col = i % kGalCols;
		const int row = i / kGalCols;
		const float cx = kGalPadX + col * (kGalCellW + kGalGapX);
		const float cy = kGalStartY + row * (kGalCellH + kGalGapY) - sGalScroll;
		if (cy + kGalCellH < 42.0f || cy > 230.0f) continue;
		if (x >= cx && x <= cx + kGalCellW && y >= cy && y <= cy + kGalCellH) return i;
	}
	return -1;
}

static bool galApplyRename(const char* newName) {
	if (!newName || !newName[0] || sGalCount <= 0) return false;
	if (sGalRenameBatch) {
		int idxList[kGalMaxItems];
		int n = 0;
		for (int i = 0; i < sGalCount; i++)
			if (sGalSel[i]) idxList[n++] = i;
		if (n <= 0) return false;
		char firstOut[512] = {};
		int okCount = 0;
		for (int k = 0; k < n; k++) {
			char stem[160];
			snprintf(stem, sizeof stem, "%s (%d)", newName, k + 1);
			char outPath[512] = {};
			if (gallery::renameItem(sGalItems[idxList[k]].path, stem, outPath, sizeof outPath)) {
				if (okCount == 0) snprintf(firstOut, sizeof firstOut, "%s", outPath);
				okCount++;
			}
		}
		galRescan(firstOut);
		char msg[96];
		snprintf(msg, sizeof msg, "Renamed %d screenshots", okCount);
		galToast(msg);
		return okCount > 0;
	}
	const int tgt = (sGalMenuTarget >= 0 && sGalMenuTarget < sGalCount) ? sGalMenuTarget : sGalFocus;
	char outPath[512] = {};
	if (gallery::renameItem(sGalItems[tgt].path, newName, outPath, sizeof outPath)) {
		galRescan(outPath);
		galToast("Renamed");
		return true;
	}
	galToast("Rename failed");
	return false;
}

static void galOpenContextMenu(int idx, float gx, float gy) {
	if (idx < 0 || idx >= sGalCount) return;
	if (!sGalSel[idx]) galApplySelect(idx, false, false);
	sGalMenuTarget = idx;
	sGalMenuX = gx;
	sGalMenuY = gy;
	sGalMenuOpen = true;
	audio::click(0.5f);
}

static void galRunMenuAction(int row) {
	const int selCount = galSelectedCount();
	if (!galMenuItemEnabled(row, selCount)) return;
	sGalMenuOpen = false;
	const char* paths[kGalMaxItems];
	const int nPaths = galCollectSelected(paths, kGalMaxItems);
	const int tgt = (sGalMenuTarget >= 0 && sGalMenuTarget < sGalCount) ? sGalMenuTarget : sGalFocus;
	switch (row) {
		case 0:  // View
			galOpenViewer(tgt);
			break;
		case 1:  // Rename / Batch Rename
			sGalRenameBatch = selCount >= 2;
			sGalRenaming = true;
			snprintf(sGalRenameBuf, sizeof sGalRenameBuf, "%s", sGalRenameBatch ? "" : sGalItems[tgt].name);
			port::textStart(sGalRenameBuf, 64, false, sGalRenameBatch ? "Batch base name" : "New name");
			break;
		case 2:  // Open File Path
			gallery::openInExplorer(paths, nPaths);
			break;
		case 3:  // Edit
			openPhotoEditor(sGalItems[tgt].path);
			break;
		case 4:  // Copy
			if (gallery::copyToClipboard(paths, nPaths)) {
				char msg[80];
				if (nPaths > 1) snprintf(msg, sizeof msg, "Copied %d screenshots", nPaths);
				else snprintf(msg, sizeof msg, "Copied to clipboard");
				galToast(msg);
			} else {
				galToast("Copy failed");
			}
			break;
		case 5:  // Delete
			sGalConfirmDel = true;
			break;
	}
}

static void drawGalleryTop() {
	topPanel(14, 10, 372, 220);
	if (sGalCount <= 0) {
		gfx::text("No screenshots yet", 200, 96, 0.56f, COL_ACCENT, ALIGN_CENTER);
		drawWrappedText("Press F2 anywhere to capture screenshots to Pictures/Fruit Slicer/Screenshots.", 200, 130, 0.34f, 320, 14.0f, COL_CREAM, ALIGN_CENTER);
		return;
	}
	const int idx = sGalFocus >= 0 && sGalFocus < sGalCount ? sGalFocus : 0;
	const gallery::Item& it = sGalItems[idx];
	int iw = 0, ih = 0;
	void* tex = gallery::getThumb(it.path, &iw, &ih);
	float px = 52, py = 22, pw = 296, ph = 128;
	gfx::rect(px, py, pw, ph, rgba(16, 12, 10, 220));
	if (tex) {
		float dx, dy, dw, dh;
		galFitRect(iw, ih, px + 2, py + 2, pw - 4, ph - 4, &dx, &dy, &dw, &dh);
		gfx::drawExternal(tex, dx, dy, dw, dh);
	}
	fitText(it.name, 200, 176, 0.44f, 344, COL_ACCENT, ALIGN_CENTER);
	char szBuf[40], meta[160];
	galFormatSize(it.size, szBuf, sizeof szBuf);
	const int selN = galSelectedCount();
	if (iw > 0 && ih > 0) snprintf(meta, sizeof meta, "%dx%d  |  %s%s", iw, ih, szBuf, selN > 1 ? "  |  Multi-selected" : "");
	else snprintf(meta, sizeof meta, "%s", szBuf);
	gfx::text(meta, 200, 196, 0.31f, COL_CREAM, ALIGN_CENTER);
	gfx::text("Click: View   Ctrl/Shift: Select   Right-click: Menu", 200, 211, 0.27f, COL_DIM, ALIGN_CENTER);
}

static void drawGalleryBottom() {
	drawHeader("Gallery");
	drawBackArrow(sFocus[SCREEN_GALLERY] == 0, sPressed == 0);
	char cnt[32];
	snprintf(cnt, sizeof cnt, "%d", sGalCount);
	gfx::text(cnt, 304, 16, 0.34f, COL_DIM, ALIGN_RIGHT);

	if (sGalCount <= 0) {
		drawPlank(28, 86, 264, 68, false, false);
		gfx::text("Press F2 to capture", 160, 110, 0.44f, COL_CREAM, ALIGN_CENTER);
		return;
	}

	gfx::setClip(0, 42, 320, 188);
	for (int i = 0; i < sGalCount; i++) {
		const int col = i % kGalCols;
		const int row = i / kGalCols;
		const float cx = kGalPadX + col * (kGalCellW + kGalGapX);
		const float cy = kGalStartY + row * (kGalCellH + kGalGapY) - sGalScroll;
		if (cy + kGalCellH < 40.0f || cy > 234.0f) continue;
		const bool sel = sGalSel[i];
		const bool foc = (i == sGalFocus);
		gfx::rect(cx - 1.5f, cy - 1.5f, kGalCellW + 3, kGalCellH + 3, sel ? COL_ACCENT : (foc ? rgba(255, 220, 140, 120) : rgba(0, 0, 0, 110)));
		gfx::rect(cx, cy, kGalCellW, kGalCellH, rgba(28, 22, 18, 240));
		int iw = 0, ih = 0;
		void* tex = gallery::getThumb(sGalItems[i].path, &iw, &ih);
		if (tex) {
			float dx, dy, dw, dh;
			galFitRect(iw, ih, cx + 3, cy + 3, kGalCellW - 6, kGalCellH - 18, &dx, &dy, &dw, &dh);
			gfx::drawExternal(tex, dx, dy, dw, dh);
		}
		fitText(sGalItems[i].name, cx + kGalCellW * 0.5f, cy + kGalCellH - 13, 0.23f, kGalCellW - 6, sel ? COL_ACCENT : COL_CREAM, ALIGN_CENTER);
	}
	gfx::clearClip();
	if (sGalRenaming) {
		gfx::rect(16, 86, 288, 68, rgba(20, 14, 10, 235));
		gfx::rect(18, 88, 284, 64, rgba(46, 32, 22, 245));
		gfx::text(sGalRenameBatch ? "Batch Rename" : "Rename Screenshot", 160, 96, 0.38f, COL_ACCENT, ALIGN_CENTER);
		fitText(sGalRenameBuf, 160, 118, 0.36f, 260, COL_CREAM, ALIGN_CENTER);
	}
}

static void drawGalleryViewerItem(int idx, float vx, float vy, float vw, float vh, float zoom, float zu, float zv) {
	if (idx < 0 || idx >= sGalCount) return;
	int iw = 0, ih = 0;
	void* tex = gallery::getThumb(sGalItems[idx].path, &iw, &ih);
	if (!tex) return;
	float dx, dy, dw, dh;
	galFitRect(iw, ih, vx + 36, vy + 36, vw - 72, vh - 56, &dx, &dy, &dw, &dh);
	float u0 = 0.0f, v0 = 0.0f, u1 = 1.0f, v1 = 1.0f;
	if (zoom > 1.01f) {
		const float hw = 0.5f / zoom;
		const float hh = 0.5f / zoom;
		const float cu = clampf(zu, hw, 1.0f - hw);
		const float cv = clampf(zv, hh, 1.0f - hh);
		u0 = cu - hw;
		u1 = cu + hw;
		v0 = cv - hh;
		v1 = cv + hh;
	}
	gfx::drawExternal(tex, dx, dy, dw, dh, u0, v0, u1, v1);
}

static void drawGalleryOverlay() {
	if (sScreen != SCREEN_GALLERY) return;
	float wx, wy, ww, wh;
	gfx::beginCorner();
	gfx::windowArea(&wx, &wy, &ww, &wh);

	if (sGalViewing && sGalCount > 0) {
		gfx::rect(wx, wy, ww, wh, rgba(10, 8, 8, 244));
		const float e = sGalSlideT * sGalSlideT;
		if (sGalSlideT > 0.01f && sGalPrevIdx != sGalViewIdx) {
			const float off = sGalSlideDir * ww * (1.0f - e);
			drawGalleryViewerItem(sGalPrevIdx, wx - off, wy, ww, wh, 1.0f, 0.5f, 0.5f);
			drawGalleryViewerItem(sGalViewIdx, wx + sGalSlideDir * ww * e, wy, ww, wh, sGalZoomAmt, sGalZoomU, sGalZoomV);
		} else {
			drawGalleryViewerItem(sGalViewIdx, wx, wy, ww, wh, sGalZoomAmt, sGalZoomU, sGalZoomV);
		}
		// Top bar
		gfx::rect(wx, wy, ww, 28, rgba(18, 12, 10, 220));
		char title[180];
		snprintf(title, sizeof title, "%s   (%d / %d)", sGalItems[sGalViewIdx].name, sGalViewIdx + 1, sGalCount);
		fitText(title, wx + ww * 0.5f, wy + 7, 0.34f, ww - 180, COL_CREAM, ALIGN_CENTER);
		gfx::sign(sprites_plank_idx, wx + ww - 102, wy + 3, 46, 22, COL_PLANK);
		gfx::text("Edit", wx + ww - 79, wy + 8, 0.30f, COL_CREAM, ALIGN_CENTER);
		gfx::sign(sprites_plank_idx, wx + ww - 52, wy + 3, 46, 22, COL_PLANK);
		gfx::text("Close", wx + ww - 29, wy + 8, 0.30f, COL_CREAM, ALIGN_CENTER);
		// Left & Right arrows (crisp vector chevrons)
		if (sGalCount > 1) {
			const float ay = wy + wh * 0.5f;
			gfx::sign(sprites_plank_idx, wx + 6, ay - 20, 24, 40, withAlpha(COL_PLANK, 0.88f));
			gfx::tri(wx + 22, ay - 8, COL_CREAM, wx + 13, ay, COL_CREAM, wx + 22, ay + 8, COL_CREAM);
			gfx::sign(sprites_plank_idx, wx + ww - 30, ay - 20, 24, 40, withAlpha(COL_PLANK, 0.88f));
			gfx::tri(wx + ww - 22, ay - 8, COL_CREAM, wx + ww - 13, ay, COL_CREAM, wx + ww - 22, ay + 8, COL_CREAM);
		}
		gfx::text(sGalZoomed ? "Drag to pan   |   Click to zoom out" : "Click image to zoom in", wx + ww * 0.5f, wy + wh - 15, 0.25f, COL_DIM, ALIGN_CENTER);
	}

	if (sGalMenuOpen) {
		static const char* const kMenuLabels[6] = {"View", "Rename", "Open File Path", "Edit", "Copy", "Delete"};
		const float mw = 112.0f, rowH = 18.0f, mh = rowH * 6 + 6;
		const float mx = clampf(sGalMenuX, wx + 4, wx + ww - mw - 4);
		const float my = clampf(sGalMenuY, wy + 4, wy + wh - mh - 4);
		const int selCount = galSelectedCount();
		gfx::rect(mx, my, mw, mh, rgba(16, 12, 10, 245));
		gfx::rect(mx + 1, my + 1, mw - 2, mh - 2, rgba(48, 34, 24, 248));
		for (int i = 0; i < 6; i++) {
			const bool en = galMenuItemEnabled(i, selCount);
			const char* lbl = (i == 1 && selCount >= 2) ? "Batch Rename" : kMenuLabels[i];
			const u32 col = !en ? rgba(130, 120, 110, 190) : (i == 5 ? rgba(255, 130, 120, 255) : COL_CREAM);
			gfx::text(lbl, mx + 8, my + 5 + i * rowH, 0.29f, col, ALIGN_LEFT);
		}
	}

	if (sGalConfirmDel) {
		gfx::rect(wx, wy, ww, wh, rgba(0, 0, 0, 160));
		const float pw = 232, ph = 86;
		const float px = wx + (ww - pw) * 0.5f, py = wy + (wh - ph) * 0.5f;
		gfx::sign(sprites_plank_idx, px, py, pw, ph, COL_PLANK);
		const int selN = galSelectedCount();
		char q[96];
		if (selN > 1) snprintf(q, sizeof q, "Delete %d screenshots permanently?", selN);
		else snprintf(q, sizeof q, "Delete this screenshot permanently?");
		fitText(q, px + pw * 0.5f, py + 18, 0.34f, pw - 20, COL_CREAM, ALIGN_CENTER);
		gfx::sign(sprites_plank_idx, px + 26, py + 48, 80, 24, COL_PLANK);
		gfx::text("Cancel", px + 66, py + 53, 0.32f, COL_CREAM, ALIGN_CENTER);
		gfx::sign(sprites_plank_idx, px + 126, py + 48, 80, 24, rgba(160, 48, 42, 255));
		gfx::text("Delete", px + 166, py + 53, 0.32f, COL_CREAM, ALIGN_CENTER);
	}

	if (sGalToastT > 0.0f && sGalToast[0]) {
		const float tw = gfx::textWidth(sGalToast, 0.32f) + 18.0f;
		const float tx = wx + (ww - tw) * 0.5f, ty = wy + wh - 34.0f;
		const float a = clampf(sGalToastT * 2.0f, 0.0f, 1.0f);
		gfx::rect(tx, ty, tw, 20, withAlpha(rgba(20, 14, 10, 225), a));
		gfx::text(sGalToast, wx + ww * 0.5f, ty + 4, 0.32f, withAlpha(COL_ACCENT, a), ALIGN_CENTER);
	}
}

static void updateGallery(const Input& in, bool wasTouching) {
	const float dt = kDt;
	if (sGalToastT > 0.0f) sGalToastT = fmaxf(0.0f, sGalToastT - dt);
	if (sGalSlideT > 0.0f) sGalSlideT = fmaxf(0.0f, sGalSlideT - dt * 4.5f);
	const float targetZ = sGalZoomed ? 2.25f : 1.0f;
	sGalZoomAmt += (targetZ - sGalZoomAmt) * clampf(dt * 12.0f, 0.0f, 1.0f);

	const bool tap = in.touching && !wasTouching;
	const bool release = !in.touching && wasTouching;
	sGalWasTouch = in.touching;

	float wx, wy, ww, wh;
	gfx::windowArea(&wx, &wy, &ww, &wh);

	// 1) Rename text input
	if (sGalRenaming) {
		const int st = port::textPoll(sGalRenameBuf, sizeof sGalRenameBuf);
		if (st == 1) {
			sGalRenaming = false;
			galApplyRename(sGalRenameBuf);
		} else if (st == -1) {
			sGalRenaming = false;
		}
		return;
	}

	// 2) Delete confirmation modal
	if (sGalConfirmDel) {
		if ((in.down & KEY_B) || (in.editorCmd & 32)) {
			sGalConfirmDel = false;
			return;
		}
		if (tap) {
			const float pw = 232, ph = 86;
			const float px = wx + (ww - pw) * 0.5f, py = wy + (wh - ph) * 0.5f;
			if (in.ty >= py + 48 && in.ty <= py + 72) {
				if (in.tx >= px + 26 && in.tx <= px + 106) {
					sGalConfirmDel = false;
					audio::click(0.5f);
				} else if (in.tx >= px + 126 && in.tx <= px + 206) {
					const char* paths[kGalMaxItems];
					const int n = galCollectSelected(paths, kGalMaxItems);
					int del = 0;
					for (int i = 0; i < n; i++)
						if (gallery::deleteItem(paths[i])) del++;
					sGalConfirmDel = false;
					galRescan();
					char msg[80];
					snprintf(msg, sizeof msg, "Deleted %d screenshot%s", del, del == 1 ? "" : "s");
					galToast(msg);
					audio::click(0.8f);
				}
			}
		}
		return;
	}

	// 3) Context menu
	if (sGalMenuOpen) {
		if ((in.down & KEY_B) || (in.editorCmd & 32)) {
			sGalMenuOpen = false;
			return;
		}
		if (tap) {
			const float mw = 112.0f, rowH = 18.0f, mh = rowH * 6 + 6;
			const float mx = clampf(sGalMenuX, wx + 4, wx + ww - mw - 4);
			const float my = clampf(sGalMenuY, wy + 4, wy + wh - mh - 4);
			if (in.tx >= mx && in.tx <= mx + mw && in.ty >= my + 3 && in.ty <= my + mh - 3) {
				const int row = (int)((in.ty - (my + 3)) / rowH);
				if (row >= 0 && row < 6) galRunMenuAction(row);
			} else {
				sGalMenuOpen = false;
			}
		}
		return;
	}

	// 4) Full-window Photo Viewer
	if (sGalViewing) {
		if ((in.down & KEY_B) || (in.editorCmd & 32)) {
			sGalViewing = false;
			sGalZoomed = false;
			audio::click(0.5f);
			return;
		}
		if ((in.down & KEY_LEFT) || in.wheel > 0) galStepViewer(-1);
		if ((in.down & KEY_RIGHT) || in.wheel < 0) galStepViewer(1);
		if (tap) {
			if (in.ty >= wy && in.ty <= wy + 28) {
				if (in.tx >= wx + ww - 52 && in.tx <= wx + ww - 6) {
					sGalViewing = false;
					sGalZoomed = false;
					audio::click(0.5f);
					return;
				}
				if (in.tx >= wx + ww - 102 && in.tx <= wx + ww - 56) {
					sGalViewing = false;
					openPhotoEditor(sGalItems[sGalViewIdx].path);
					return;
				}
			}
			if (sGalCount > 1 && in.ty >= wy + wh * 0.5f - 26 && in.ty <= wy + wh * 0.5f + 26) {
				if (in.tx >= wx && in.tx <= wx + 34) {
					galStepViewer(-1);
					return;
				}
				if (in.tx >= wx + ww - 34 && in.tx <= wx + ww) {
					galStepViewer(1);
					return;
				}
			}
			int iw = 0, ih = 0;
			gallery::getThumb(sGalItems[sGalViewIdx].path, &iw, &ih);
			float dx, dy, dw, dh;
			galFitRect(iw, ih, wx + 36, wy + 36, ww - 72, wh - 56, &dx, &dy, &dw, &dh);
			if (in.tx >= dx && in.tx <= dx + dw && in.ty >= dy && in.ty <= dy + dh) {
				sGalViewDown = true;
				sGalViewMoved = false;
				sGalViewDownX = in.tx;
				sGalViewDownY = in.ty;
				sGalViewStartU = sGalZoomU;
				sGalViewStartV = sGalZoomV;
			}
		}
		if (in.touching && sGalViewDown) {
			const float mdx = (float)(in.tx - sGalViewDownX);
			const float mdy = (float)(in.ty - sGalViewDownY);
			if (fabsf(mdx) + fabsf(mdy) > 5.0f) sGalViewMoved = true;
			if (sGalViewMoved && (sGalZoomed || sGalZoomAmt > 1.05f)) {
				int iw = 0, ih = 0;
				gallery::getThumb(sGalItems[sGalViewIdx].path, &iw, &ih);
				float dx, dy, dw, dh;
				galFitRect(iw, ih, wx + 36, wy + 36, ww - 72, wh - 56, &dx, &dy, &dw, &dh);
				galPanViewer(mdx, mdy, dw, dh);
			}
		}
		if (release && sGalViewDown) {
			sGalViewDown = false;
			if (!sGalViewMoved) {
				int iw = 0, ih = 0;
				gallery::getThumb(sGalItems[sGalViewIdx].path, &iw, &ih);
				float dx, dy, dw, dh;
				galFitRect(iw, ih, wx + 36, wy + 36, ww - 72, wh - 56, &dx, &dy, &dw, &dh);
				if (!sGalZoomed) {
					sGalZoomU = clampf((in.tx - dx) / fmaxf(1.0f, dw), 0.0f, 1.0f);
					sGalZoomV = clampf((in.ty - dy) / fmaxf(1.0f, dh), 0.0f, 1.0f);
					sGalZoomed = true;
				} else {
					sGalZoomed = false;
				}
				audio::click(0.45f);
			}
		}
		return;
	}

	// 5) Grid mode
	if ((in.down & KEY_B) || (in.editorCmd & 32)) {
		audio::click(0.5f);
		goTo(SCREEN_RECORDS, -1);
		return;
	}
	const int rows = (sGalCount + kGalCols - 1) / kGalCols;
	const float maxScroll = fmaxf(0.0f, rows * (kGalCellH + kGalGapY) - 180.0f);
	if (in.wheel != 0) sGalScroll = clampf(sGalScroll - in.wheel * 34.0f, 0.0f, maxScroll);
	if (in.down & KEY_LEFT && sGalCount > 0) {
		sGalFocus = (sGalFocus - 1 + sGalCount) % sGalCount;
		galApplySelect(sGalFocus, false, false);
	}
	if (in.down & KEY_RIGHT && sGalCount > 0) {
		sGalFocus = (sGalFocus + 1) % sGalCount;
		galApplySelect(sGalFocus, false, false);
	}
	if (in.down & KEY_UP && sGalCount > 0) {
		sGalFocus = (sGalFocus - kGalCols + sGalCount) % sGalCount;
		galApplySelect(sGalFocus, false, false);
	}
	if (in.down & KEY_DOWN && sGalCount > 0) {
		sGalFocus = (sGalFocus + kGalCols) % sGalCount;
		galApplySelect(sGalFocus, false, false);
	}
	if ((in.down & KEY_A) && sGalCount > 0) galOpenViewer(sGalFocus);

	if (in.rightDown) {
		const int hit = galGridHit((float)in.rx, (float)in.ry);
		if (hit >= 0) galOpenContextMenu(hit, (float)in.rx, (float)in.ry);
		return;
	}

	if (tap) {
		if (in.tx < 48 && in.ty < 42) {
			audio::click(0.5f);
			goTo(SCREEN_RECORDS, -1);
			return;
		}
		const int hit = galGridHit((float)in.tx, (float)in.ty);
		if (hit >= 0) {
			sGalHoldIdx = hit;
			sGalHoldT = 0.0f;
			sGalHoldX = in.tx;
			sGalHoldY = in.ty;
		} else {
			sGalHoldIdx = -1;
		}
	}
	if (in.touching && sGalHoldIdx >= 0) {
		const float dist = fabsf((float)(in.tx - sGalHoldX)) + fabsf((float)(in.ty - sGalHoldY));
		if (dist < 10.0f) {
			sGalHoldT += dt;
			if (sGalHoldT >= 0.55f) {
				const int tgt = sGalHoldIdx;
				sGalHoldIdx = -1;
				galOpenContextMenu(tgt, (float)in.tx, (float)in.ty);
			}
		} else {
			sGalHoldIdx = -1;
		}
	}
	if (release && sGalHoldIdx >= 0) {
		const int hit = sGalHoldIdx;
		sGalHoldIdx = -1;
		if (in.ctrlHeld || in.shiftHeld) {
			galApplySelect(hit, in.ctrlHeld, in.shiftHeld);
			audio::click(0.45f);
		} else {
			galApplySelect(hit, false, false);
			galOpenViewer(hit);
		}
	}
}
#endif