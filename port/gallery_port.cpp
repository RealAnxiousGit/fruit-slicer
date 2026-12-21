// Desktop-exclusive (Windows & Linux) screenshot Gallery OS helpers.
#include "gallery_port.h"

#include "port.h"

#if PORT_GALLERY
#include <SDL3/SDL.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <shlobj.h>
#else
#include <dirent.h>
#include <unistd.h>
#endif

#include "gfx_sdl.h"
#include "photo_io.h"
#include "port_api.h"

namespace gallery {
static char sDir[512];

static void ensureDir() {
	if (sDir[0]) return;
	const char* pics = SDL_GetUserFolder(SDL_FOLDER_PICTURES);
	if (pics) {
		char base[440];
		snprintf(base, sizeof base, "%sFruit Slicer/", pics);
		SDL_CreateDirectory(base);
		snprintf(sDir, sizeof sDir, "%sFruit Slicer/Screenshots", pics);
	} else {
		port::dataPath(sDir, sizeof sDir, "Screenshots");
	}
	SDL_CreateDirectory(sDir);
}

const char* screenshotsDir() {
	ensureDir();
	return sDir;
}

static bool validExt(const char* name, char* outExt, size_t extCap) {
	const char* dot = strrchr(name, '.');
	if (!dot || dot == name) return false;
	char lo[12] = {};
	for (int i = 0; i < 11 && dot[i]; i++) lo[i] = (char)tolower((unsigned char)dot[i]);
	if (strcmp(lo, ".png") != 0 && strcmp(lo, ".jpg") != 0 && strcmp(lo, ".jpeg") != 0 && strcmp(lo, ".webp") != 0)
		return false;
	snprintf(outExt, extCap, "%s", dot);
	return true;
}

static void splitStem(const char* filename, char* stem, size_t cap) {
	const char* dot = strrchr(filename, '.');
	const size_t len = (dot && dot > filename) ? (size_t)(dot - filename) : strlen(filename);
	const size_t n = len < cap - 1 ? len : cap - 1;
	memcpy(stem, filename, n);
	stem[n] = 0;
}

static int cmpNewest(const void* a, const void* b) {
	const Item* x = (const Item*)a;
	const Item* y = (const Item*)b;
	if (x->mtime != y->mtime) return x->mtime > y->mtime ? -1 : 1;
	return strcmp(y->name, x->name);
}

int scan(Item* out, int cap) {
	if (!out || cap <= 0) return 0;
	ensureDir();
	int n = 0;
#ifdef _WIN32
	char pat[600];
	snprintf(pat, sizeof pat, "%s\\*", sDir);
	WIN32_FIND_DATAA fd;
	HANDLE h = FindFirstFileA(pat, &fd);
	if (h == INVALID_HANDLE_VALUE) return 0;
	do {
		if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
		char ext[12];
		if (!validExt(fd.cFileName, ext, sizeof ext)) continue;
		if (n >= cap) break;
		Item& it = out[n++];
		splitStem(fd.cFileName, it.name, sizeof it.name);
		snprintf(it.path, sizeof it.path, "%s\\%s", sDir, fd.cFileName);
		snprintf(it.ext, sizeof it.ext, "%s", ext);
		ULARGE_INTEGER ui;
		ui.LowPart = fd.ftLastWriteTime.dwLowDateTime;
		ui.HighPart = fd.ftLastWriteTime.dwHighDateTime;
		it.mtime = (long long)(ui.QuadPart / 10000000ull);
		it.size = ((unsigned long long)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
	} while (FindNextFileA(h, &fd));
	FindClose(h);
#else
	DIR* d = opendir(sDir);
	if (!d) return 0;
	while (struct dirent* de = readdir(d)) {
		if (de->d_name[0] == '.') continue;
		char ext[12];
		if (!validExt(de->d_name, ext, sizeof ext)) continue;
		char full[600];
		snprintf(full, sizeof full, "%s/%s", sDir, de->d_name);
		struct stat st;
		if (stat(full, &st) != 0 || !S_ISREG(st.st_mode)) continue;
		if (n >= cap) break;
		Item& it = out[n++];
		splitStem(de->d_name, it.name, sizeof it.name);
		snprintf(it.path, sizeof it.path, "%s", full);
		snprintf(it.ext, sizeof it.ext, "%s", ext);
		it.mtime = (long long)st.st_mtime;
		it.size = (unsigned long long)st.st_size;
	}
	closedir(d);
#endif
	if (n > 1) qsort(out, (size_t)n, sizeof(Item), cmpNewest);
	return n;
}

static void cleanStem(const char* in, char* out, size_t cap) {
	size_t w = 0;
	for (const char* p = in; *p && w + 1 < cap; p++) {
		const unsigned char c = (unsigned char)*p;
		if (c < 32 || c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') continue;
		out[w++] = (char)c;
	}
	while (w > 0 && (out[w - 1] == ' ' || out[w - 1] == '.')) w--;
	out[w] = 0;
}

bool renameItem(const char* fullPath, const char* newStem, char* outPath, int outSize) {
	if (!fullPath || !newStem || !newStem[0]) return false;
	char stem[128];
	cleanStem(newStem, stem, sizeof stem);
	if (!stem[0]) return false;
	const char* slash = strrchr(fullPath, '/');
	const char* bslash = strrchr(fullPath, '\\');
	const char* sep = bslash && (!slash || bslash > slash) ? bslash : slash;
	if (!sep) return false;
	const char* dot = strrchr(sep + 1, '.');
	const char* ext = dot ? dot : ".png";
	const int dirLen = (int)(sep - fullPath) + 1;
	char dst[600];
	snprintf(dst, sizeof dst, "%.*s%s%s", dirLen, fullPath, stem, ext);
	if (strcmp(dst, fullPath) == 0) {
		if (outPath && outSize > 0) snprintf(outPath, outSize, "%s", dst);
		return true;
	}
	if (rename(fullPath, dst) != 0) return false;
	if (outPath && outSize > 0) snprintf(outPath, outSize, "%s", dst);
	return true;
}

bool deleteItem(const char* fullPath) {
	if (!fullPath || !fullPath[0]) return false;
	return remove(fullPath) == 0;
}

bool openInExplorer(const char* const* paths, int count) {
	ensureDir();
#ifdef _WIN32
	if (count > 0 && paths && paths[0]) {
		CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
		wchar_t wDir[MAX_PATH] = {};
		MultiByteToWideChar(CP_UTF8, 0, sDir, -1, wDir, MAX_PATH);
		PIDLIST_ABSOLUTE folderPidl = ILCreateFromPathW(wDir);
		if (folderPidl) {
			PCUITEMID_CHILD children[64];
			PIDLIST_ABSOLUTE fullItems[64];
			int nItems = 0;
			for (int i = 0; i < count && i < 64; i++) {
				wchar_t wFile[MAX_PATH] = {};
				MultiByteToWideChar(CP_UTF8, 0, paths[i], -1, wFile, MAX_PATH);
				PIDLIST_ABSOLUTE p = ILCreateFromPathW(wFile);
				if (p) {
					fullItems[nItems] = p;
					children[nItems] = ILFindLastID(p);
					nItems++;
				}
			}
			const HRESULT hr = nItems > 0 ? SHOpenFolderAndSelectItems(folderPidl, (UINT)nItems, children, 0) : E_FAIL;
			for (int i = 0; i < nItems; i++) ILFree(fullItems[i]);
			ILFree(folderPidl);
			if (SUCCEEDED(hr)) return true;
		}
	}
	wchar_t wDir[MAX_PATH] = {};
	MultiByteToWideChar(CP_UTF8, 0, sDir, -1, wDir, MAX_PATH);
	return (INT_PTR)ShellExecuteW(nullptr, L"explore", wDir, nullptr, nullptr, SW_SHOWNORMAL) > 32;
#else
	if (count > 0 && paths && paths[0]) {
		char cmd[2048];
		int pos = snprintf(cmd, sizeof cmd, "dbus-send --session --dest=org.freedesktop.FileManager1 --type=method_call /org/freedesktop/FileManager1 org.freedesktop.FileManager1.ShowItems array:string:");
		for (int i = 0; i < count && i < 16 && pos < (int)sizeof(cmd) - 80; i++) {
			pos += snprintf(cmd + pos, sizeof(cmd) - (size_t)pos, "%s\"file://%s\"", i > 0 ? "," : "", paths[i]);
		}
		snprintf(cmd + pos, sizeof(cmd) - (size_t)pos, " string:\"\" >/dev/null 2>&1 &");
		if (system(cmd) == 0) return true;
	}
	char cmd[640];
	snprintf(cmd, sizeof cmd, "xdg-open \"%s\" >/dev/null 2>&1 &", sDir);
	return system(cmd) == 0;
#endif
}

bool copyToClipboard(const char* const* paths, int count) {
	if (!paths || count <= 0) return false;
#ifdef _WIN32
	size_t bytes = sizeof(DROPFILES) + 2;
	for (int i = 0; i < count; i++) bytes += (strlen(paths[i]) + 1) * sizeof(wchar_t);
	HGLOBAL hMem = GlobalAlloc(GHND, bytes);
	if (!hMem) return false;
	DROPFILES* df = (DROPFILES*)GlobalLock(hMem);
	df->pFiles = sizeof(DROPFILES);
	df->fWide = TRUE;
	wchar_t* dst = (wchar_t*)((char*)df + sizeof(DROPFILES));
	for (int i = 0; i < count; i++) {
		const int len = MultiByteToWideChar(CP_UTF8, 0, paths[i], -1, dst, 512);
		if (len > 0) dst += len;
	}
	*dst = 0;
	GlobalUnlock(hMem);
	if (!OpenClipboard(nullptr)) {
		GlobalFree(hMem);
		return false;
	}
	EmptyClipboard();
	const bool ok = SetClipboardData(CF_HDROP, hMem) != nullptr;
	CloseClipboard();
	if (!ok) GlobalFree(hMem);
	return ok;
#else
	char cmd[2048];
	if (count == 1) {
		snprintf(cmd, sizeof cmd, "(wl-copy --type image/png < \"%s\" || xclip -selection clipboard -t image/png -i \"%s\") >/dev/null 2>&1 &", paths[0], paths[0]);
		return system(cmd) == 0;
	}
	int pos = snprintf(cmd, sizeof cmd, "printf '");
	for (int i = 0; i < count && i < 16 && pos < (int)sizeof(cmd) - 80; i++) {
		pos += snprintf(cmd + pos, sizeof(cmd) - (size_t)pos, "file://%s\\n", paths[i]);
	}
	snprintf(cmd + pos, sizeof(cmd) - (size_t)pos, "' | (wl-copy --type text/uri-list || xclip -selection clipboard -t text/uri-list) >/dev/null 2>&1 &");
	return system(cmd) == 0;
#endif
}

struct Thumb {
	char path[512];
	SDL_Texture* tex;
	int w, h;
};
static constexpr int kMaxThumbs = 48;
static Thumb sThumbs[kMaxThumbs];
static int sThumbNext = 0;

void clearThumbs() {
	for (auto& t : sThumbs) {
		if (t.tex) SDL_DestroyTexture(t.tex);
		t = {};
	}
	sThumbNext = 0;
}

void* getThumb(const char* fullPath, int* outW, int* outH) {
	if (!fullPath || !fullPath[0] || !gfx::renderer()) return nullptr;
	for (const auto& t : sThumbs) {
		if (t.tex && strcmp(t.path, fullPath) == 0) {
			if (outW) *outW = t.w;
			if (outH) *outH = t.h;
			return t.tex;
		}
	}
	SDL_Surface* s = SDL_LoadPNG(fullPath);
	SDL_Texture* tex = nullptr;
	int w = 0, h = 0;
	if (s) {
		w = s->w;
		h = s->h;
		tex = SDL_CreateTextureFromSurface(gfx::renderer(), s);
		SDL_DestroySurface(s);
	} else {
		photo_io::ImageRGBA16 img;
		if (!photo_io::loadImage(fullPath, &img)) return nullptr;
		w = img.w;
		h = img.h;
		tex = SDL_CreateTexture(gfx::renderer(), SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, w, h);
		if (!tex) return nullptr;
		std::vector<uint8_t> rgba((size_t)w * (size_t)h * 4);
		for (size_t i = 0; i < rgba.size(); i++) rgba[i] = (uint8_t)((img.px[i] + 128) / 257);
		SDL_UpdateTexture(tex, nullptr, rgba.data(), w * 4);
	}
	if (!tex) return nullptr;
	SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_LINEAR);
	Thumb& slot = sThumbs[sThumbNext % kMaxThumbs];
	sThumbNext = (sThumbNext + 1) % kMaxThumbs;
	if (slot.tex) SDL_DestroyTexture(slot.tex);
	snprintf(slot.path, sizeof slot.path, "%s", fullPath);
	slot.tex = tex;
	slot.w = w;
	slot.h = h;
	if (outW) *outW = w;
	if (outH) *outH = h;
	return tex;
}
}  // namespace gallery
#endif
