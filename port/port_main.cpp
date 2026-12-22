// Windows, Linux and Android entry point: the window, the keyboard, the mouse and touch.
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#if !defined(_WIN32)
#include <sys/stat.h>
#include <unistd.h>
#else
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif
#ifdef __ANDROID__
#include <jni.h>
#endif
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

#include "app.h"
#include "common.h"
#include "gfx_sdl.h"
#include "mods.h"
#include "port_api.h"
#include "render.h"

namespace port {
#if PORT_GALLERY
static bool sShotPending = false;
#endif
static bool sRestartPending = false;
static bool sRestartSelf = false;
struct AssetFile {
	SDL_IOStream* io;
	u8* mem;
	size_t memSize;
	size_t memPos;
};

AssetFile* fileOpen(const char* fullPath) {
	SDL_IOStream* io = SDL_IOFromFile(fullPath, "rb");
	return io ? new AssetFile{io, nullptr, 0, 0} : nullptr;
}

AssetFile* assetOpenRaw(const char* path) {
	char full[512];
#if PORT_ANDROID
	snprintf(full, sizeof full, "romfs/%s", path);
#else
	snprintf(full, sizeof full, "%sromfs/%s", SDL_GetBasePath() ? SDL_GetBasePath() : "", path);
#endif
	SDL_IOStream* io = SDL_IOFromFile(full, "rb");
	if (!io) return nullptr;
	return new AssetFile{io, nullptr, 0, 0};
}

AssetFile* assetOpen(const char* path) {
	u8* buf = nullptr;
	size_t sz = 0;
	if (mods::readAudioAsFsa1(path, &buf, &sz)) {
		return new AssetFile{nullptr, buf, sz, 0};
	}
	return assetOpenRaw(path);
}
size_t assetRead(void* out, size_t bytes, AssetFile* a) {
	if (a->mem) {
		size_t avail = a->memPos < a->memSize ? a->memSize - a->memPos : 0;
		size_t take = bytes < avail ? bytes : avail;
		if (take > 0) memcpy(out, a->mem + a->memPos, take);
		a->memPos += take;
		return take;
	}
	size_t total = 0;
	while (total < bytes) {
		const size_t got = SDL_ReadIO(a->io, (u8*)out + total, bytes - total);
		if (got == 0) break;
		total += got;
	}
	return total;
}
long assetSize(AssetFile* a) { return a->mem ? (long)a->memSize : (long)SDL_GetIOSize(a->io); }
void assetClose(AssetFile* a) {
	if (a->mem) free(a->mem);
	if (a->io) SDL_CloseIO(a->io);
	delete a;
}

static char sDataDir[400];
void dataPath(char* out, size_t size, const char* name) { snprintf(out, size, "%s%s", sDataDir, name); }
void ensureDataDir() {
	if (sDataDir[0]) {
#if !defined(_WIN32)
		mkdir(sDataDir, 0755);
#endif
	}
}

static bool sRunning = true;
bool running() {
	// The loading screen runs before the main loop, so a close request has to be seen here too.
	SDL_PumpEvents();
	if (SDL_HasEvent(SDL_EVENT_QUIT)) sRunning = false;
	return sRunning;
}

static char sTyped[128];
static int sTypeMax, sTypeResult;
static bool sTyping, sTypeNumeric;
static bool sTextEdActive = false;
static TextKeyEvent sTextEdQ[64];
static int sTextEdHead = 0, sTextEdTail = 0;
static void textEdPush(unsigned char code, unsigned char shift, char ch) {
	int next = (sTextEdHead + 1) % 64;
	if (next == sTextEdTail) return;
	sTextEdQ[sTextEdHead] = {code, shift, ch};
	sTextEdHead = next;
}
void textEdStart() {
	if (sTextEdActive) return;
	sTextEdActive = true;
	sTextEdHead = sTextEdTail = 0;
	if (gfx::window()) SDL_StartTextInput(gfx::window());
}
void textEdStop() {
	if (!sTextEdActive) return;
	sTextEdActive = false;
	sTextEdHead = sTextEdTail = 0;
	if (!sTyping && gfx::window()) SDL_StopTextInput(gfx::window());
}
bool textEdActive() { return sTextEdActive; }
bool textEdPoll(TextKeyEvent* out) {
	if (!out || sTextEdTail == sTextEdHead) return false;
	*out = sTextEdQ[sTextEdTail];
	sTextEdTail = (sTextEdTail + 1) % 64;
	return true;
}
void clipboardSet(const char* text) {
	if (text) SDL_SetClipboardText(text);
}
bool clipboardGet(char* out, int size) {
	if (!out || size <= 0) return false;
	out[0] = 0;
	char* s = SDL_GetClipboardText();
	if (!s) return false;
	snprintf(out, (size_t)size, "%s", s);
	SDL_free(s);
	return out[0] != 0;
}
void textStart(const char* current, int maxLen, bool numericOnly, const char* hint) {
	(void)hint;
	snprintf(sTyped, sizeof sTyped, "%s", current);
	sTypeMax = maxLen < (int)sizeof sTyped - 1 ? maxLen : (int)sizeof sTyped - 1;
	sTypeResult = 0;
	sTypeNumeric = numericOnly;
	sTyping = true;
#if defined(__ANDROID__) && defined(SDL_PROP_TEXTINPUT_TYPE_NUMBER)
	if (numericOnly) {
		SDL_PropertiesID props = SDL_CreateProperties();
		SDL_SetNumberProperty(props, SDL_PROP_TEXTINPUT_TYPE_NUMBER, SDL_TEXTINPUT_TYPE_NUMBER);
		SDL_StartTextInputWithProperties(gfx::window(), props);
		SDL_DestroyProperties(props);
	} else {
		SDL_StartTextInput(gfx::window());  // on a phone, this brings up the on-screen keyboard
	}
#else
	SDL_StartTextInput(gfx::window());  // on a phone, this brings up the on-screen keyboard
#endif
}
int textPoll(char* out, size_t size) {
	snprintf(out, size, "%s", sTyped);
	return sTypeResult;
}
void textStop() {
	if (sTyping) SDL_StopTextInput(gfx::window());
	sTyping = false;
	sTypeNumeric = false;
}
static void textArrived(const char* s) {
	if (!sTyping || sTypeResult) return;
	for (int n = (int)strlen(sTyped); *s && n < sTypeMax; s++) {
		if ((unsigned char)*s >= 128) continue;
		if (sTypeNumeric && (*s < '0' || *s > '9')) continue;
		sTyped[n++] = *s;
		sTyped[n] = 0;
	}
}
// While a name is being typed every key belongs to it, so a letter can't also move through the menus.
static bool textKey(SDL_Keycode key) {
	if (!sTyping || sTypeResult) return false;
	const size_t n = strlen(sTyped);
	if (key == SDLK_BACKSPACE && n) sTyped[n - 1] = 0;
	else if (key == SDLK_RETURN || key == SDLK_KP_ENTER) sTypeResult = 1;
	else if (key == SDLK_ESCAPE || key == SDLK_AC_BACK) sTypeResult = -1;
	return true;
}
#ifdef AUTOTEST
void testTextInject(const char* s) { textArrived(s); }
void testTextBackspace() { textKey(SDLK_BACKSPACE); }
void testTextFinish(bool accept) { textKey(accept ? SDLK_RETURN : SDLK_ESCAPE); }
#endif

bool spSupported() { return false; }
void spUserName(char* out, size_t size) {
	if (out && size) snprintf(out, size, "Player");
}
void spSetEnabled(bool) {}
bool spPublish(const void*, int) { return false; }
bool spPopInbox(void*, int, int*) { return false; }
}  // namespace port

// ---------------------------------------------------------------- controllers
// Any pad SDL knows: Xbox, PlayStation, Switch and generic. Confirm and Back follow the pad's own labels,
// so A confirms on a Switch pad and Cross on a PlayStation one.
static SDL_Gamepad* sPad;
static u32 sPadHeld;      // menu buttons held on the pad
static u32 sStickDirs;    // directions the left stick is pushed past the menu threshold
static float sDirRepeat;  // seconds until a held direction repeats

static u32 padBits(SDL_Gamepad* pad, Uint8 button) {
	switch (button) {
		case SDL_GAMEPAD_BUTTON_DPAD_UP: return KEY_UP;
		case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return KEY_DOWN;
		case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return KEY_LEFT;
		case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return KEY_RIGHT;
		case SDL_GAMEPAD_BUTTON_START: return KEY_START;
		case SDL_GAMEPAD_BUTTON_BACK: return KEY_SELECT;
		case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: return KEY_L;
		case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: return KEY_R;
		default: break;
	}
	switch (SDL_GetGamepadButtonLabel(pad, (SDL_GamepadButton)button)) {
		case SDL_GAMEPAD_BUTTON_LABEL_A: case SDL_GAMEPAD_BUTTON_LABEL_CROSS: return KEY_A;
		case SDL_GAMEPAD_BUTTON_LABEL_B: case SDL_GAMEPAD_BUTTON_LABEL_CIRCLE: return KEY_B;
		case SDL_GAMEPAD_BUTTON_LABEL_X: case SDL_GAMEPAD_BUTTON_LABEL_SQUARE: return KEY_X;
		case SDL_GAMEPAD_BUTTON_LABEL_Y: case SDL_GAMEPAD_BUTTON_LABEL_TRIANGLE: return KEY_Y;
		default: break;
	}
	if (button == SDL_GAMEPAD_BUTTON_SOUTH) return KEY_A;
	if (button == SDL_GAMEPAD_BUTTON_EAST) return KEY_B;
	if (button == SDL_GAMEPAD_BUTTON_WEST) return KEY_X;
	if (button == SDL_GAMEPAD_BUTTON_NORTH) return KEY_Y;
	return 0;
}

static float axis(SDL_GamepadAxis a) { return sPad ? SDL_GetGamepadAxis(sPad, a) / 32767.0f : 0; }

// Once a frame: the sticks and the trigger, and the left stick as menu directions with key-like repeat.
static void readPad(Input& in, float dt) {
	if (!sPad) return;
	static u32 sTrigHeld = 0;
	float lx = axis(SDL_GAMEPAD_AXIS_LEFTX), ly = axis(SDL_GAMEPAD_AXIS_LEFTY);
	float sx = lx + axis(SDL_GAMEPAD_AXIS_RIGHTX), sy = ly + axis(SDL_GAMEPAD_AXIS_RIGHTY);
	in.stickX = sx < -1 ? -1 : (sx > 1 ? 1 : sx);
	in.stickY = sy < -1 ? -1 : (sy > 1 ? 1 : sy);
	const float lt = axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER), rt = axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);
	in.stickSlice = rt > 0.35f;
	if (fabsf(in.stickX) > 0.25f || fabsf(in.stickY) > 0.25f || lt > 0.35f || rt > 0.35f || sPadHeld != 0)
		in.mode = 1 + INPUT_PAD;
	u32 trig = 0;
	if (lt > 0.35f) trig |= KEY_ZL;
	if (rt > 0.35f && !app::inFieldView()) trig |= KEY_ZR;
	const u32 freshTrig = trig & ~sTrigHeld;
	in.down |= freshTrig;
	in.repeat |= freshTrig;
	sTrigHeld = trig;
	u32 dirs = sPadHeld & (KEY_UP | KEY_DOWN | KEY_LEFT | KEY_RIGHT);  // the D-pad repeats like the stick
	if (lx < -0.6f) dirs |= KEY_LEFT;
	if (lx > 0.6f) dirs |= KEY_RIGHT;
	if (ly < -0.6f) dirs |= KEY_UP;
	if (ly > 0.6f) dirs |= KEY_DOWN;
	u32 fresh = dirs & ~sStickDirs;
	if (fresh) {
		in.down |= fresh;
		in.repeat |= fresh;
		sDirRepeat = 0.4f;
	} else if (dirs) {
		sDirRepeat -= dt;
		if (sDirRepeat <= 0) {
			in.repeat |= dirs;
			sDirRepeat = 0.11f;
		}
	}
	sStickDirs = dirs;
	in.held |= sPadHeld | dirs | trig;
}

static void openPad(SDL_JoystickID id) {
	if (sPad) return;
	sPad = SDL_OpenGamepad(id);
	if (sPad) fprintf(stderr, "[pad] %s\n", SDL_GetGamepadName(sPad) ? SDL_GetGamepadName(sPad) : "?");
}

static u32 keyBits(SDL_Keycode k) {
	switch (k) {
		case SDLK_UP: case SDLK_W: return KEY_UP;
		case SDLK_DOWN: case SDLK_S: return KEY_DOWN;
		case SDLK_LEFT: case SDLK_A: return KEY_LEFT;
		case SDLK_RIGHT: case SDLK_D: return KEY_RIGHT;
		case SDLK_RETURN: case SDLK_SPACE: return KEY_A;
		case SDLK_ESCAPE: case SDLK_AC_BACK: return KEY_B | KEY_START;
		case SDLK_Q: return KEY_L;  // Orchard Blast's charm slots, Shop tabs, Stats tabs
		case SDLK_E: return KEY_R;
		case SDLK_R: return KEY_X;  // Orchard Blast's level-up card Reroll
		case SDLK_Z: case SDLK_1: case SDLK_PAGEUP: return KEY_ZL;
		case SDLK_C: case SDLK_2: case SDLK_PAGEDOWN: return KEY_ZR;
#ifdef BOSS_TEST_APP
		case SDLK_TAB: return KEY_TAB;
		case SDLK_I: return KEY_SELECT;
#else
		case SDLK_TAB: case SDLK_I: return KEY_SELECT;  // Orchard Blast's Inventory
#endif
		default: return 0;
	}
}

namespace port {
void updateAfterQuit();  // update_port.cpp
}

int main(int, char**) {
#ifdef __linux__
	// WSL has a GPU, but left alone its OpenGL often falls back to drawing on the CPU.
	if (SDL_getenv("WSL_DISTRO_NAME") && !SDL_getenv("GALLIUM_DRIVER")) SDL_setenv_unsafe("GALLIUM_DRIVER", "d3d12", 1);
#endif
	SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "1");
	SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1");  // the click that focuses the window still counts
	SDL_SetHint(SDL_HINT_ANDROID_TRAP_BACK_BUTTON, "1");
	SDL_SetHint(SDL_HINT_WINDOWS_INTRESOURCE_ICON, "1");  // the title bar uses the icon inside the exe
	SDL_SetAppMetadata("Fruit Slicer", nullptr, "com.realanxiousgit.fruitslicer");
	if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS)) {
		fprintf(stderr, "[boot] %s\n", SDL_GetError());
		return 1;
	}
	if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD)) fprintf(stderr, "[pad] no controller support: %s\n", SDL_GetError());
	// The full look by default, except on a phone with little memory: it starts on the light settings.
	gIsNew3ds = !gfx::lowMemory();
	gHas3dScreen = false;
	gRng.s = (u32)SDL_GetTicks() | 0x51CE0001u;
#ifdef LAB
	// The Lab keeps its own folder and starts fresh each run, so it never touches a player's save.
	char* pref = SDL_GetPrefPath("RealAnxiousGit", "FruitSlicerLab");
#elif defined(BOSS_TEST_APP)
	// Boss Test isolates its folder and skips save writes so it never corrupts player saves.
	char* pref = SDL_GetPrefPath("RealAnxiousGit", "FruitSlicerBossTest");
#else
	char* pref = SDL_GetPrefPath("RealAnxiousGit", "FruitSlicer");
#endif
	snprintf(port::sDataDir, sizeof port::sDataDir, "%s", pref ? pref : "");
	SDL_free(pref);
	port::ensureDataDir();
#ifdef LAB
	{
		char save[460];
		port::dataPath(save, sizeof save, "save.bin");
		remove(save);
	}
#endif
	if (!app::init()) {
		SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Fruit Slicer", "The game's files could not be loaded. Keep the romfs folder beside the game.", nullptr);
		SDL_Quit();
		return 1;
	}
	gRng.s = (u32)SDL_GetTicks() | 0x51CE0001u;

	port::displayStart();

	app::showLoading();

	bool held = false, moved = false, midHeld = false;
	float mx = 0, my = 0, rmx = 0, rmy = 0;
	u32 keysHeld = 0;
	// Accumulate edge inputs across render-only frames (steps == 0) at 144Hz+ so Esc/clicks/wheel never drop.
	u32 pendDown = 0, pendRepeat = 0;
	int pendWheel = 0;
	bool pendRight = false, pendTap = false, pendReleaseAfter = false;
	u8 pendMode = 0, pendEditorCmd = 0;
	Uint64 lastTouchMs = 0;
	const Uint64 kStep = 1000000000ull / 60;
	Uint64 last = SDL_GetTicksNS(), owed = kStep;
#ifdef TEST_SHOTS
	Uint64 workNs = 0, statFrom = last;
	u32 statDraws = 0, statSteps = 0, statTris = 0, statCalls = 0;
	float presentTotal = 0;
#endif
#if defined(AUTOTEST) || defined(TEST_SHOTS)
	const char* shotDir = SDL_getenv("FRUIT_SLICER_SHOTS");
	u32 frameNo = 0;
#endif

	while (port::running()) {
		// The game always advances 60 steps a second of real time, however fast frames can be shown.
#ifdef TEST_BALANCE
		int steps = 20;
#else
		int steps = 1;
#endif
#if !defined(AUTOTEST) || defined(TEST_REALTIME)  // test builds run flat out unless asked to keep real time
		Uint64 now = SDL_GetTicksNS();
		owed += now - last;
		last = now;
		if (port::gVsyncOn && owed > kStep * 3 / 4 && owed < kStep * 5 / 4) owed = kStep;  // vsync's small jitter isn't a missed frame
		steps = (int)(owed / kStep);
#if PORT_WEB || PORT_ANDROID
		if (steps == 0) {
#if PORT_WEB
			SDL_Delay((Uint32)((kStep - owed) / 1000000 + 1));  // gives the page back to the browser meanwhile
#else
			SDL_DelayPrecise(kStep - owed);
#endif
			continue;
		}
		owed -= steps * kStep;
		if (steps > 6) steps = 6;
		gfx::setInterpAlpha(1.0f);
#else
		// Desktop: decouple render rate from 60Hz fixed simulation tick so 144Hz+/FreeSync/G-Sync stay silky smooth.
		static Uint64 lastRender = 0;
		const int capFps = port::maxFpsTarget();
		if (capFps > 0) {
			const Uint64 renderStep = 1000000000ull / (Uint64)capFps;
			const Uint64 elapsedR = lastRender ? (now - lastRender) : renderStep;
			if (elapsedR < renderStep && steps == 0) {
				SDL_DelayPrecise(renderStep - elapsedR);
				continue;
			}
		}
		lastRender = now;
		if (steps > 0) {
			owed -= steps * kStep;
			if (steps > 6) steps = 6;
		}
		gfx::setInterpAlpha(clampf((float)owed / (float)kStep, 0.0f, 1.0f));
#endif
#endif
#ifdef TEST_SHOTS
		Uint64 workFrom = SDL_GetTicksNS();
		statSteps += steps;
#endif
#if PORT_WEB
		// The game fills the browser page and follows its size (outside fullscreen, which the browser sizes).
		{
			static int pageW = 0, pageH = 0;
			const int w = EM_ASM_INT({ return window.innerWidth; }), h = EM_ASM_INT({ return window.innerHeight; });
			if ((w != pageW || h != pageH) && !(SDL_GetWindowFlags(gfx::window()) & SDL_WINDOW_FULLSCREEN)) {
				pageW = w;
				pageH = h;
				SDL_SetWindowSize(gfx::window(), w, h);
			}
		}
#endif
		Input in{};
		SDL_Event e;
		bool pressedNow = false, releaseAfter = false;
		while (SDL_PollEvent(&e)) {
			switch (e.type) {
				case SDL_EVENT_QUIT:
					port::sRunning = false;
					break;
				case SDL_EVENT_WINDOW_DISPLAY_CHANGED:
				case SDL_EVENT_DISPLAY_CURRENT_MODE_CHANGED:
					port::applyVsync();  // moved to a screen with another refresh rate
					break;
				case SDL_EVENT_RENDER_TARGETS_RESET:
				case SDL_EVENT_RENDER_DEVICE_RESET:
					gfx::reloadAllTextures();
					break;
				case SDL_EVENT_TEXT_INPUT:
					if (port::sTextEdActive) {
						for (const char* p = e.text.text; p && *p; p++) {
							const unsigned char c = (unsigned char)*p;
							if (c >= 32 && c < 127) port::textEdPush(port::TKEY_CHAR, 0, (char)c);
						}
					} else {
						port::textArrived(e.text.text);
					}
					break;
				case SDL_EVENT_KEY_DOWN: {
					if (port::sTextEdActive) {
						const bool ctrl = (e.key.mod & SDL_KMOD_CTRL) != 0;
						const unsigned char sh = (e.key.mod & SDL_KMOD_SHIFT) ? 1 : 0;
						if (ctrl && e.key.key == SDLK_A) port::textEdPush(port::TKEY_SELECT_ALL, 0, 0);
						else if (ctrl && e.key.key == SDLK_C) port::textEdPush(port::TKEY_COPY, 0, 0);
						else if (ctrl && e.key.key == SDLK_X) port::textEdPush(port::TKEY_CUT, 0, 0);
						else if (ctrl && e.key.key == SDLK_V) port::textEdPush(port::TKEY_PASTE, 0, 0);
						else if (e.key.key == SDLK_LEFT) port::textEdPush(port::TKEY_LEFT, sh, 0);
						else if (e.key.key == SDLK_RIGHT) port::textEdPush(port::TKEY_RIGHT, sh, 0);
						else if (e.key.key == SDLK_HOME) port::textEdPush(port::TKEY_HOME, sh, 0);
						else if (e.key.key == SDLK_END) port::textEdPush(port::TKEY_END, sh, 0);
						else if (e.key.key == SDLK_BACKSPACE) port::textEdPush(port::TKEY_BACKSPACE, 0, 0);
						else if (e.key.key == SDLK_DELETE) port::textEdPush(port::TKEY_DELETE, 0, 0);
						else if (e.key.key == SDLK_RETURN || e.key.key == SDLK_KP_ENTER) port::textEdPush(port::TKEY_ENTER, 0, 0);
						else if (e.key.key == SDLK_ESCAPE || e.key.key == SDLK_AC_BACK) port::textEdPush(port::TKEY_ESC, 0, 0);
						in.mode = 1 + INPUT_KEYMOUSE;
						break;
					}
					u32 b = keyBits(e.key.key);
					const bool handledText = port::textKey(e.key.key);
					const bool sysShortcut = e.key.key == SDLK_F11 || (e.key.key == SDLK_RETURN && (e.key.mod & SDL_KMOD_ALT)) || e.key.key == SDLK_F3
#if PORT_GALLERY
					    || e.key.key == SDLK_F2
#endif
					    || e.key.key == SDLK_R;
					if (e.key.key != SDLK_AC_BACK && (b != 0 || sysShortcut || handledText)) in.mode = 1 + INPUT_KEYMOUSE;
					if (handledText) break;
					if (e.key.key == SDLK_F11 || (e.key.key == SDLK_RETURN && (e.key.mod & SDL_KMOD_ALT))) {
						if (!e.key.repeat) port::toggleFullscreen();
						break;
					}
					if (e.key.key == SDLK_F3) {
						if (!e.key.repeat) port::toggleOverlay();
						break;
					}
#if PORT_GALLERY
					if (e.key.key == SDLK_F2) {
						if (!e.key.repeat) port::sShotPending = true;
						break;
					}
					if (!port::sTyping) {
						const bool ctrl = (e.key.mod & SDL_KMOD_CTRL) != 0;
						const bool shift = (e.key.mod & SDL_KMOD_SHIFT) != 0;
						if (ctrl && e.key.key == SDLK_Z) {
							in.editorCmd |= shift ? 2 : 1;
							break;
						}
						if (ctrl && e.key.key == SDLK_Y) {
							in.editorCmd |= 2;
							break;
						}
						if (ctrl && e.key.key == SDLK_A && !e.key.repeat) {
							in.editorCmd |= 128;
							break;
						}
						if (e.key.key == SDLK_EQUALS || e.key.key == SDLK_KP_PLUS) in.editorCmd |= 8;
						if (e.key.key == SDLK_MINUS || e.key.key == SDLK_KP_MINUS) in.editorCmd |= 16;
						if (e.key.key == SDLK_ESCAPE && !e.key.repeat) in.editorCmd |= 32;
						if ((e.key.key == SDLK_DELETE || e.key.key == SDLK_BACKSPACE) && !e.key.repeat) in.editorCmd |= 64;
					}
#endif
					if (e.key.key == SDLK_R && !port::sTyping) {
						if (!e.key.repeat) port::sRestartPending = true;
						break;
					}
					in.repeat |= b;
					if (!e.key.repeat) {
						in.down |= b;
						keysHeld |= b;
					}
					break;
				}
				case SDL_EVENT_KEY_UP:
					keysHeld &= ~keyBits(e.key.key);
					break;
				case SDL_EVENT_FINGER_DOWN:
				case SDL_EVENT_FINGER_MOTION:
				case SDL_EVENT_FINGER_UP:
					lastTouchMs = SDL_GetTicks();
					in.mode = 1 + INPUT_TOUCH;
					break;
				case SDL_EVENT_FINGER_CANCELED:
					held = false;
					break;
				case SDL_EVENT_MOUSE_MOTION: {
					mx = e.motion.x;
					my = e.motion.y;
					moved = true;
					const bool fromTouch = e.motion.which == SDL_TOUCH_MOUSEID || (lastTouchMs != 0 && SDL_GetTicks() - lastTouchMs < 400);
					if (e.motion.which == SDL_TOUCH_MOUSEID) lastTouchMs = SDL_GetTicks();
					if (fromTouch) in.mode = 1 + INPUT_TOUCH;
					else in.mode = 1 + INPUT_KEYMOUSE;
					break;
				}
				case SDL_EVENT_MOUSE_WHEEL:
					in.wheel += e.wheel.y > 0 ? 1 : (e.wheel.y < 0 ? -1 : 0);
					if (e.wheel.which != SDL_TOUCH_MOUSEID) in.mode = 1 + INPUT_KEYMOUSE;
					break;
				case SDL_EVENT_MOUSE_BUTTON_DOWN:
					if (e.button.which == SDL_TOUCH_MOUSEID) lastTouchMs = SDL_GetTicks();
					in.mode = 1 + (e.button.which == SDL_TOUCH_MOUSEID ? INPUT_TOUCH : INPUT_KEYMOUSE);
					if (e.button.button == SDL_BUTTON_LEFT) {
						mx = e.button.x;
						my = e.button.y;
						held = true;
						pressedNow = true;
					} else if (e.button.button == SDL_BUTTON_RIGHT) {
						rmx = e.button.x;
						rmy = e.button.y;
						in.rightDown = true;
					} else if (e.button.button == SDL_BUTTON_MIDDLE) {
						mx = e.button.x;
						my = e.button.y;
						midHeld = true;
					}
					break;
				case SDL_EVENT_MOUSE_BUTTON_UP:
					if (e.button.button == SDL_BUTTON_LEFT) {
						mx = e.button.x;
						my = e.button.y;
						// A quick tap on a slow device can start and end between two frames. The game still sees it.
						if (pressedNow) releaseAfter = true;
						else held = false;
					} else if (e.button.button == SDL_BUTTON_MIDDLE) {
						midHeld = false;
					}
					break;
				case SDL_EVENT_GAMEPAD_ADDED:
					openPad(e.gdevice.which);
					break;
				case SDL_EVENT_GAMEPAD_REMOVED:
					if (sPad && SDL_GetGamepadID(sPad) == e.gdevice.which) {
						// Unplugged mid-run: the game pauses, and any other pad still plugged in takes over.
						SDL_CloseGamepad(sPad);
						sPad = nullptr;
						sPadHeld = sStickDirs = 0;
						app::notifySuspended();
						int n = 0;
						SDL_JoystickID* ids = SDL_GetGamepads(&n);
						if (ids && n > 0) openPad(ids[0]);
						SDL_free(ids);
					}
					break;
				case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
					if (sPad && e.gbutton.which == SDL_GetGamepadID(sPad)) {
						in.mode = 1 + INPUT_PAD;
						u32 b = padBits(sPad, e.gbutton.button);
						in.down |= b;
						in.repeat |= b;
						sPadHeld |= b;
					}
					break;
				case SDL_EVENT_GAMEPAD_BUTTON_UP:
					if (sPad && e.gbutton.which == SDL_GetGamepadID(sPad)) sPadHeld &= ~padBits(sPad, e.gbutton.button);
					break;
				case SDL_EVENT_WINDOW_FOCUS_LOST:
				case SDL_EVENT_DID_ENTER_BACKGROUND:
					held = false;
					keysHeld = 0;
					app::notifySuspended();
					break;
				case SDL_EVENT_DID_ENTER_FOREGROUND:
					gfx::syncWindowSize();
					gfx::ensureTextures();
					audioport::resume();
					break;
				case SDL_EVENT_AUDIO_DEVICE_ADDED:
					audioport::resume();
					break;
				case SDL_EVENT_WINDOW_SAFE_AREA_CHANGED:
					gfx::syncWindowSize();
					break;
				case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
				case SDL_EVENT_WINDOW_RESIZED:
					held = false;
					releaseAfter = false;
					gfx::syncWindowSize();
					gfx::ensureTextures();
					app::notifyResized();
					break;
				default:
					break;
			}
		}
		in.held = keysHeld;
		readPad(in, steps / 60.0f);
		float rx = mx, ry = my;
		int winW = 0, winH = 0, pixW = 0, pixH = 0;
		if (SDL_GetWindowSize(gfx::window(), &winW, &winH) && winW > 0 && winH > 0 &&
		    SDL_GetWindowSizeInPixels(gfx::window(), &pixW, &pixH) && pixW > 0 && pixH > 0) {
			rx = mx * ((float)pixW / (float)winW);
			ry = my * ((float)pixH / (float)winH);
		} else {
			SDL_RenderCoordinatesFromWindow(gfx::renderer(), mx, my, &rx, &ry);
		}
		rx *= gfx::renderScaleNow();  // Render Scale draws at another size than the window
		ry *= gfx::renderScaleNow();
		int tx = 0, ty = 0;
		gfx::windowToGame(rx, ry, app::inFieldView(), &tx, &ty);
		in.tx = tx;
		in.ty = ty;
		in.touching = held;
#if PORT_GALLERY
		{
			const SDL_Keymod mods = SDL_GetModState();
			in.ctrlHeld = (mods & SDL_KMOD_CTRL) != 0;
			in.shiftHeld = (mods & SDL_KMOD_SHIFT) != 0;
			in.middleHeld = midHeld;
			const bool* ks = SDL_GetKeyboardState(nullptr);
			if (ks && !port::sTyping) {
				in.spaceHeld = ks[SDL_SCANCODE_SPACE];
				if (ks[SDL_SCANCODE_BACKSLASH]) in.editorCmd |= 4;
			}
			float rpx = rmx, rpy = rmy;
			if (winW > 0 && winH > 0 && pixW > 0 && pixH > 0) {
				rpx = rmx * ((float)pixW / (float)winW);
				rpy = rmy * ((float)pixH / (float)winH);
			}
			rpx *= gfx::renderScaleNow();
			rpy *= gfx::renderScaleNow();
			gfx::windowToGame(rpx, rpy, false, &in.rx, &in.ry);
		}
#endif
		in.hoverSlice = false;
#if PORT_MOUSE
		// Slice Without Holding: moving the mouse slices gameplay via hoverSlice, without faking UI clicks.
		static int movingFrames = 0;
		const bool mouseMoved = moved && in.mode != 1 + INPUT_TOUCH && gInputMode != INPUT_TOUCH;
		if (gSave.sliceNoHold && app::inFieldView()) {
			movingFrames = mouseMoved ? 4 : (movingFrames > 0 ? movingFrames - 1 : 0);
			in.hoverSlice = movingFrames > 0;
		} else {
			movingFrames = 0;
		}
#endif
		in.hovering = moved && !held && in.mode != 1 + INPUT_TOUCH && gInputMode != INPUT_TOUCH;
		moved = false;
		// Preserve edge inputs across render-only frames (steps == 0) and deliver them on the next 60Hz tick.
		pendDown |= in.down;
		pendRepeat |= in.repeat;
		pendWheel += in.wheel;
		if (in.rightDown) pendRight = true;
		pendEditorCmd |= in.editorCmd;
		if (pressedNow) pendTap = true;
		if (releaseAfter) pendReleaseAfter = true;
		if (in.mode) pendMode = in.mode;
		if (steps > 0) {
			in.down = pendDown;
			in.repeat = pendRepeat;
			in.wheel = pendWheel;
			in.rightDown = pendRight;
			in.editorCmd = pendEditorCmd;
			if (pendTap) in.touching = true;
			if (pendMode) in.mode = pendMode;
			if (pendReleaseAfter) held = false;
			pendDown = pendRepeat = 0;
			pendWheel = 0;
			pendRight = pendTap = pendReleaseAfter = false;
			pendMode = pendEditorCmd = 0;
		} else {
			// Keep held true if a quick tap started and ended before a logic tick saw it.
			if (pendTap && releaseAfter) held = true;
			in.down = in.repeat = 0;
			in.wheel = 0;
			in.rightDown = false;
		}

#if defined(AUTOTEST) || defined(TEST_SHOTS)
		if (shotDir) {
			// Test runs ask for a picture by creating a file; bots get one every few seconds as well.
			char path[300];
			snprintf(path, sizeof path, "%s/shot", shotDir);
			SDL_PathInfo info;
			if (SDL_GetPathInfo(path, &info)) {
				char name[300];
				SDL_IOStream* f = SDL_IOFromFile(path, "r");
				size_t n = f ? SDL_ReadIO(f, name, sizeof name - 1) : 0;
				if (f) SDL_CloseIO(f);
				name[n] = 0;
				while (n > 0 && (name[n - 1] == '\n' || name[n - 1] == '\r')) name[--n] = 0;
				SDL_RemovePath(path);
				snprintf(path, sizeof path, "%s/%s.png", shotDir, name);
				gfx::requestShot(path);
			}
#ifdef AUTOTEST
			if (++frameNo % 150 == 0) {
				snprintf(path, sizeof path, "%s/f%06u.png", shotDir, frameNo);
				gfx::requestShot(path);
			}
#endif
		}
#endif
		Uint64 frameFrom = SDL_GetTicksNS();
		if (!app::frame(in, steps)) break;
		port::hardwareCheck((SDL_GetTicksNS() - frameFrom) / 1e6f - gfx::presentMs());
#ifdef TEST_SHOTS
		workNs += SDL_GetTicksNS() - workFrom;
		presentTotal += gfx::presentMs();
		statTris += gfx::trisDrawn();
		statCalls += gfx::drawCalls;
		if (++statDraws == 120) {
			double secs = (SDL_GetTicksNS() - statFrom) / 1e9;
			fprintf(stderr, "[perf] %.1f draws/s, %.1f steps/s, draw+update %.2f ms (present %.2f ms), tris %u calls %u\n", statDraws / secs, statSteps / secs, workNs / 1e6 / statDraws, presentTotal / statDraws, statTris / statDraws, statCalls / statDraws);
			statDraws = statSteps = statTris = statCalls = 0;
			workNs = 0;
			presentTotal = 0;
			statFrom = SDL_GetTicksNS();
		}
#endif
	}
	app::shutdown();
	SDL_Quit();
	port::updateAfterQuit();  // a finished update starts the new version now
#if !PORT_ANDROID && !PORT_WEB
	if (port::sRestartSelf) {
#ifdef _WIN32
		char exe[1024] = {};
		if (GetModuleFileNameA(nullptr, exe, sizeof exe - 1) > 0) {
			STARTUPINFOA si = {};
			si.cb = sizeof si;
			PROCESS_INFORMATION pi = {};
			char cmd[1030];
			snprintf(cmd, sizeof cmd, "\"%s\"", exe);
			if (CreateProcessA(exe, cmd, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
				CloseHandle(pi.hThread);
				CloseHandle(pi.hProcess);
			}
		}
#elif defined(__linux__)
		char exe[1024] = {};
		ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
		if (n > 0) {
			exe[n] = 0;
			execl(exe, exe, (char*)nullptr);
		}
#endif
	}
#endif
	return 0;
}

// Vibration: the phone's own motor. Controllers rumble through SDL's gamepad API instead.
namespace port {
#if PORT_WEB
// Always a new tab, so the game's own page never leaves the game. A link with target _blank never
// replaces this page: if the browser blocks the new tab, nothing happens.
void openLink(const char* url) {
	EM_ASM({
		const link = document.createElement('a');
		link.href = UTF8ToString($0);
		link.target = '_blank';
		link.rel = 'noopener noreferrer';
		document.body.appendChild(link);
		link.click();
		link.remove();
	}, url);
}
#else
void openLink(const char* url) { SDL_OpenURL(url); }
#endif

// Score cards. A phone keeps only the newest one, in the game's own files, and lends it to the app the
// player picks through CardProvider (android/.../CardProvider.java). A computer keeps every one.
static char sCardPath[400];
static bool sCardWaiting;

void shareCard(float x, float y, float w, float h) {
	char name[64];
	const time_t now = time(nullptr);
	strftime(name, sizeof name, "Fruit Slicer %Y-%m-%d %H-%M-%S.png", localtime(&now));
	char folder[300];
#if PORT_ANDROID
	const char* base = SDL_GetAndroidInternalStoragePath();
	snprintf(folder, sizeof folder, "%s/cards/", base ? base : ".");
	SDL_CreateDirectory(folder);
	SDL_EnumerateDirectory(folder, [](void* dir, const char*, const char* file) {
		char old[400];
		snprintf(old, sizeof old, "%s%s", (const char*)dir, file);
		SDL_RemovePath(old);
		return SDL_ENUM_CONTINUE;
	}, folder);
#else
	const char* pics = SDL_GetUserFolder(SDL_FOLDER_PICTURES);
	if (pics) {
		snprintf(folder, sizeof folder, "%sFruit Slicer/", pics);
	} else {
		dataPath(folder, sizeof folder, "Score Cards/");
	}
	SDL_CreateDirectory(folder);
#endif
	snprintf(sCardPath, sizeof sCardPath, "%s%s", folder, name);
	gfx::requestShotArea(sCardPath, x, y, w, h);
	sCardWaiting = true;
}

bool quickRestartTriggered() {
	const bool r = sRestartPending;
	sRestartPending = false;
	return r;
}

void restartApp() {
	sRestartSelf = true;
	sRunning = false;
}

void applyRawMouse() {
#if !PORT_ANDROID && !PORT_WEB
	SDL_SetHint(SDL_HINT_MOUSE_RELATIVE_SYSTEM_SCALE, gSave.rawMouse ? "1" : "0");
#endif
}

bool screenshotTriggered() {
#if PORT_GALLERY
	const bool v = sShotPending;
	sShotPending = false;
	return v;
#else
	return false;
#endif
}

bool nextScreenshotPath(char* out, int size) {
	if (!out || size <= 0) return false;
#if !PORT_GALLERY
	return false;
#else
	char name[64];
	const time_t now = time(nullptr);
	strftime(name, sizeof name, "FruitSlicer_%Y%m%d_%H%M%S.png", localtime(&now));
	char folder[320];
	const char* pics = SDL_GetUserFolder(SDL_FOLDER_PICTURES);
	if (pics) {
		snprintf(folder, sizeof folder, "%sFruit Slicer/", pics);
		SDL_CreateDirectory(folder);
		snprintf(folder, sizeof folder, "%sFruit Slicer/Screenshots/", pics);
	} else {
		dataPath(folder, sizeof folder, "Screenshots/");
	}
	SDL_CreateDirectory(folder);
	snprintf(out, size, "%s%s", folder, name);
#ifdef _WIN32
	// Normalize Windows path separators cleanly without duplicate slashes.
	int w = 0;
	for (int i = 0; out[i] && w + 1 < size; i++) {
		char c = (out[i] == '/') ? '\\' : out[i];
		if (c == '\\' && w > 1 && out[w - 1] == '\\') continue;
		out[w++] = c;
	}
	out[w] = 0;
#else
	int w = 0;
	for (int i = 0; out[i] && w + 1 < size; i++) {
		char c = out[i];
		if (c == '/' && w > 0 && out[w - 1] == '/') continue;
		out[w++] = c;
	}
	out[w] = 0;
#endif
	return true;
#endif
}

#if PORT_ANDROID
static bool androidShare(const char* path) {
	JNIEnv* env = (JNIEnv*)SDL_GetAndroidJNIEnv();
	jobject act = (jobject)SDL_GetAndroidActivity();
	if (!env || !act) return false;
	jclass c = env->GetObjectClass(act);
	env->DeleteLocalRef(act);
	jmethodID m = env->GetStaticMethodID(c, "shareCard", "(Ljava/lang/String;)Z");
	bool ok = false;
	if (m) {
		jstring jp = env->NewStringUTF(path);
		ok = env->CallStaticBooleanMethod(c, m, jp);
		env->DeleteLocalRef(jp);
	}
	if (env->ExceptionCheck()) {
		env->ExceptionClear();
		ok = false;
	}
	env->DeleteLocalRef(c);
	return ok;
}
#endif

int shareCardPoll(const char** note) {
	*note = nullptr;
	if (!sCardWaiting) return 0;
	const int r = gfx::shotResult();
	if (r == 0) return 0;
	sCardWaiting = false;
	if (r < 0) {
		*note = "The picture couldn't be saved.";
		return -1;
	}
#if PORT_ANDROID
	if (!androidShare(sCardPath)) {
		*note = "Sharing isn't working right now.";
		return -1;
	}
	*note = "Pick where to send it.";
#elif PORT_WEB
	// The picture is in the page's own files; the browser hands it over as a download.
	const char* slash = strrchr(sCardPath, '/');
	EM_ASM({
		const data = FS.readFile(UTF8ToString($0));
		const link = document.createElement('a');
		link.href = URL.createObjectURL(new Blob([data], {type: 'image/png'}));
		link.download = UTF8ToString($1);
		document.body.appendChild(link);
		link.click();
		link.remove();
		setTimeout(() => URL.revokeObjectURL(link.href), 10000);
		FS.unlink(UTF8ToString($0));
	}, sCardPath, slash ? slash + 1 : sCardPath);
	*note = "Saved to your downloads.";
#else
	*note = SDL_GetUserFolder(SDL_FOLDER_PICTURES) ? "Saved in Pictures, in Fruit Slicer." : "Saved in the game's Score Cards folder.";
#endif
	return 1;
}

void vibrate(float strength, int ms) {
	if (!gSave.vibration) return;
#if PORT_ANDROID
	static SDL_Haptic* motor = nullptr;
	static bool tried = false;
	if (!tried) {
		tried = true;
		if (SDL_InitSubSystem(SDL_INIT_HAPTIC)) {
			int n = 0;
			SDL_HapticID* ids = SDL_GetHaptics(&n);
			if (ids && n > 0) motor = SDL_OpenHaptic(ids[0]);
			SDL_free(ids);
			if (motor && !SDL_InitHapticRumble(motor)) {
				SDL_CloseHaptic(motor);
				motor = nullptr;
			}
		}
	}
	if (motor) SDL_PlayHapticRumble(motor, strength, (Uint32)ms);
#endif
	if (sPad) SDL_RumbleGamepad(sPad, (Uint16)(strength * 65535), (Uint16)(strength * 0.6f * 65535), (Uint32)ms);
}
}  // namespace port
