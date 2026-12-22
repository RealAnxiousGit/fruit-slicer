// What every port provides to the shared game, besides render.h, audio_port.h and model3d_internal.h.
#pragma once
#include <stddef.h>

namespace port {
struct AssetFile;
// Read-only game files, by path inside the assets ("audio/click.pcm").
AssetFile* assetOpen(const char* path);
AssetFile* assetOpenRaw(const char* path);  // reads romfs directly, bypassing mods
size_t assetRead(void* out, size_t bytes, AssetFile* f);
long assetSize(AssetFile* f);
void assetClose(AssetFile* f);  // also stops a stream on it first
// 3DS only: music arrives on a background thread, so a slow cartridge read never holds up a frame.
// streamStart begins reading `bytes` into `out` (once per file; later calls do nothing), and streamDone
// gives how many bytes have arrived so far, or -1 if a read failed. With packedBytes, the file holds that
// many bytes of ADPCM (adpcm.h): `out` needs kAdpcmRoom spare bytes, and streamDone stays at 0 until all of it is unpacked.
void streamStart(AssetFile* f, void* out, size_t bytes, size_t packedBytes = 0);
long streamDone(AssetFile* f);
// Any file by its whole path, read the same way: the player's own songs (Windows, Linux and Android only).
AssetFile* fileOpen(const char* fullPath);

// Writable files: saves, and anything a player might want to send in.
void dataPath(char* out, size_t size, const char* name);
void ensureDataDir();

// False once the system or player wants the game closed.
bool running();

// Updates (update.cpp). One network job at a time, in the background; each start replaces the last.
const char* updateRepo();   // the game's GitHub repository, "owner/name"
const char* updateAsset();  // the end of the release file name this build installs, or null if it can't
bool netGetText(const char* url);                            // false if there's no network to use
bool netDownload(const char* url, unsigned long long size);  // fetches a release file and installs it
int netPoll(float* progress);  // 0 still working, 1 done, -1 failed
char* netText();               // a finished text fetch, kept until the next start
const char* netError();        // short diagnostic string after a failed netPoll (empty if none)
void updateRestart();          // once the game has closed, start the new version (3DS: back to HOME)

// Typing a short name. On the 3DS, textStart shows the system keyboard and the answer is ready when it returns.
// Elsewhere the letters arrive from the keyboard or on-screen keyboard while the game keeps running.
void textStart(const char* current, int maxLen, bool numericOnly = false, const char* hint = nullptr);
int textPoll(char* out, size_t size);  // the text so far: 0 still typing, 1 finished, -1 cancelled
void textStop();
#ifdef AUTOTEST
void testTextInject(const char* s);
void testTextBackspace();
void testTextFinish(bool accept);
#endif

// Opens a web page in the system browser (Windows, Linux and Android only: the main menu's link icons).
void openLink(const char* url);

// Score cards (Windows, Linux and Android only): keeps this part of the top screen, in its own units, from
// the next finished frame as a picture. Windows and Linux save it in Pictures, in a Fruit Slicer folder;
// Android hands it to the share sheet. shareCardPoll: 0 still waiting, 1 done, -1 failed, with a line to show.
void shareCard(float x, float y, float w, float h);
int shareCardPoll(const char** note);

// 3DS StreetPass mailbox service hooks (stubbed out on Universal ports).
bool spSupported();
void spUserName(char* out, size_t size);
void spSetEnabled(bool on);
bool spPublish(const void* data, int size);
bool spPopInbox(void* outBuf, int cap, int* outLen);

// Online leaderboards: independent background HTTP/HTTPS GET or POST (jsonBody != nullptr).
bool lbRequest(const char* url, const char* jsonBody);
int lbPoll();           // 0 working, 1 done, -1 failed
const char* lbText();   // finished response text, kept until next lbRequest

// Desktop F2 screenshot shortcut (stubbed false on 3DS / non-desktop ports).
bool screenshotTriggered();
bool nextScreenshotPath(char* out, int size);
// Desktop R quick restart shortcut (stubbed false on 3DS / non-desktop ports).
bool quickRestartTriggered();
// Cleanly relaunches the desktop app (used after toggling HDR swapchain mode).
void restartApp();
// Clipboard and rich text-box editing (desktop Photo Editor; stubbed elsewhere).
void clipboardSet(const char* text);
bool clipboardGet(char* out, int size);
enum TextKeyCode : unsigned char {
	TKEY_NONE = 0,
	TKEY_CHAR = 1,
	TKEY_LEFT = 2,
	TKEY_RIGHT = 3,
	TKEY_HOME = 4,
	TKEY_END = 5,
	TKEY_BACKSPACE = 6,
	TKEY_DELETE = 7,
	TKEY_ENTER = 8,
	TKEY_ESC = 9,
	TKEY_SELECT_ALL = 10,
	TKEY_COPY = 11,
	TKEY_CUT = 12,
	TKEY_PASTE = 13,
};
struct TextKeyEvent {
	unsigned char code;
	unsigned char shift;
	char ch;
};
void textEdStart();
void textEdStop();
bool textEdActive();
bool textEdPoll(TextKeyEvent* out);
}  // namespace port
