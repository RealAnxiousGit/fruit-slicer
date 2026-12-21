// Desktop-exclusive (Windows & Linux) screenshot Gallery OS helpers.
#pragma once
#include <stddef.h>

namespace gallery {
struct Item {
	char name[128];   // filename without extension
	char path[512];   // full path on disk
	char ext[12];     // extension including dot (e.g. ".png")
	long long mtime;
	unsigned long long size;
};

const char* screenshotsDir();
int scan(Item* out, int cap);
bool renameItem(const char* fullPath, const char* newStem, char* outPath, int outSize);
bool deleteItem(const char* fullPath);
bool openInExplorer(const char* const* paths, int count);
bool copyToClipboard(const char* const* paths, int count);
void clearThumbs();
// Returns SDL_Texture* cast to void* (owned by gallery cache until clearThumbs()).
void* getThumb(const char* fullPath, int* outW, int* outH);
}  // namespace gallery
