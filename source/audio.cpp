#include "audio.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "adpcm.h"
#include "audio_port.h"
#include "port_api.h"
#include "shop.h"
#if defined(PORT_HAS_VORBIS) && PORT_HAS_VORBIS
#define FS_OGG 1
#include "song_decoder.h"
#else
#define FS_OGG 0
#endif
#if PORT_CUSTOM_MUSIC
#include "custom_music.h"
#endif

namespace audio {
static Clip sSfx[SFX_COUNT];
static Clip sMusicClip;      // only the current track is ever in memory
static s16* sMusicRetired;   // the hardware may still read the old track for a moment
static int sMusicRetiredFrames;
static Clip sFuse;
static int sCurrent = MUSIC_NONE;
static bool sFuseOn;
static bool sReady;

static const char* const kSfxFiles[SFX_COUNT] = {
	"swish0", "swish1", "swish2", "shing",
	"crisp0", "crisp1", "juicy0", "juicy1", "soft0", "soft1", "melon0", "melon1",
	"knock", "shell",
	"throw", "boom",
	"combo3", "combo4", "combo5", "combo6", "combo8", "combo10",
	"strike", "click", "power", "freeze", "fever", "go", "over", "best", "gold",
	"finale_rise", "finale_hit", "finale_burst",
	"coin", "plink", "shopbell",
	"clang", "open", "roar", "bossin", "victory", "pop",
	"laugh", "chuckle", "whoosh", "launch", "levelup",
	"boss_blip", "train_whistle", "bubbles",
	"ach_in", "ach_jingle", "ach_out", "mythic_drop", "camera",
};
static_assert(sizeof kSfxFiles / sizeof kSfxFiles[0] == SFX_COUNT, "every sound needs a file name");
// How much of the mix one sound may take. A new sound is turned down if the ones still playing have
// used this up, so a long Frenzy stays at the level of a quiet moment instead of piling up to clipping.
static constexpr float kSfxGain = 0.7f;
static constexpr float kMaxPeak = 0.7f;        // what the start of a sound may add at once; music takes the rest
static constexpr float kMaxPower = 0.16f * 0.16f;  // the sound effects together, as RMS squared
static constexpr float kMinShare = 0.35f;      // however busy it gets, a slice stays audible
static constexpr float kPeakFade = 0.05f;      // seconds for a sound's opening hit to fade by about two thirds
static constexpr int kLiveCount = 24;
// Every combo sound hits as hard as the loudest slices, however big the combo. One landing over
// another drops to keep the pair at about that level, but never so far that it gets lost.
static constexpr float kComboLoud = 0.15f;      // RMS of its loudest tenth of a second
static constexpr float kComboMinStack = 0.6f;
static constexpr float kComboMinShare = 0.7f;

struct Live {
	float born, length, peak, power;
	bool combo;
};
static Live sLive[kLiveCount];
static int sLiveNext;
static float sClock;
static float sClipPeak[SFX_COUNT], sClipPower[SFX_COUNT], sClipLoud[SFX_COUNT];

static bool isCombo(int s) { return s >= SFX_COMBO3 && s <= SFX_COMBO10; }

// These run far louder and longer than the rest.
static float clipTrim(Sfx s) {
	switch (s) {
		case SFX_BOOM: return 0.6f;
		case SFX_FINALE_BURST: return 0.75f;
		default: return 1.0f;
	}
}

static void measureClip(int s, const Clip& c) {
	float peak = 0;
	double sum = 0;
	for (u32 i = 0; i < c.samples; i++) {
		float a = c.pcm[i] / 32768.0f;
		sum += a * a;
		if (a < 0) a = -a;
		if (a > peak) peak = a;
	}
	sClipPeak[s] = peak;
	sClipPower[s] = c.samples ? (float)(sum / c.samples) : 0;
	if (!isCombo(s)) return;
	const u32 window = c.rate / 10;
	double power = 0, loudest = 0;
	for (u32 i = 0; i < c.samples; i++) {
		const double a = c.pcm[i] / 32768.0;
		power += a * a;
		if (i >= window) {
			const double old = c.pcm[i - window] / 32768.0;
			power -= old * old;
		}
		if (power > loudest) loudest = power;
	}
	sClipLoud[s] = (float)sqrt(loudest / (c.samples < window ? c.samples : window));
}

// Sounds are cued the moment something happens, so silence at the front of a file would be heard as
// lag. Everything before the sound really starts goes, with a tiny fade in so that no click is added.
static void trimLeadIn(Clip& c) {
	s16 peak = 0;
	for (u32 i = 0; i < c.samples; i++) {
		const s16 a = c.pcm[i] < 0 ? (s16)-(c.pcm[i] + 1) : c.pcm[i];
		if (a > peak) peak = a;
	}
	const s16 gate = peak / 25;
	u32 first = 0;
	while (first < c.samples && c.pcm[first] < gate && c.pcm[first] > -gate) first++;
	const u32 fade = c.rate / 1000;
	if (first >= c.samples) return;
	if (first > fade) {
		c.samples -= first - fade;
		memmove(c.pcm, c.pcm + (first - fade), c.samples * sizeof(s16));
	}
	for (u32 i = 0; i < fade && i < c.samples; i++) c.pcm[i] = (s16)(c.pcm[i] * (float)i / fade);
}

// How much of its full volume a new sound may have, and notes it as playing. Sliders are not part
// of this, so turning sound down keeps the same balance.
static float makeRoom(Sfx s, float gain, float seconds, float minShare) {
	float busyPeak = 0, busyPower = 0;
	for (const Live& l : sLive) {
		const float age = sClock - l.born;
		if (age >= l.length) continue;
		busyPeak += l.peak * expf(-age / kPeakFade);
		busyPower += l.power * (1.0f - age / l.length);
	}
	const float peak = gain * sClipPeak[s], power = gain * gain * sClipPower[s];
	float share = 1;
	if (peak > 0 && busyPeak + peak > kMaxPeak) share = (kMaxPeak - busyPeak) / peak;
	if (power > 0 && busyPower + power > kMaxPower) {
		const float room = kMaxPower > busyPower ? sqrtf((kMaxPower - busyPower) / power) : 0.0f;
		if (room < share) share = room;
	}
	if (share < minShare) share = minShare;
	sLive[sLiveNext] = {sClock, seconds, peak * share, power * share * share, isCombo(s)};
	sLiveNext = (sLiveNext + 1) % kLiveCount;
	return share;
}

static const char* const kTrackFiles[kTrackCount] = {
	"music_menu", "music_play", "music_meadow", "music_lantern", "music_zen", "music_moss", "music_bamboo", "music_clouds",
#define SHOP_TRACK(name, price, line, file, bpm) file,
#include "shop_items.inc"
};
// Beats per minute. The made tracks are composed at these; the recorded ones were measured from the
// files and loop on whole bars. Every track starts on the first beat of a bar.
static constexpr float kTrackBpm[kTrackCount] = {
	62, 84, 56, 68, 50, 44, 48, 40,
#define SHOP_TRACK(name, price, line, file, bpm) bpm,
#include "shop_items.inc"
};
// What each screen plays on Auto: menus, games, and Zen.
static constexpr int kAutoTrack[MUSIC_COUNT] = {0, 1, 4};
static constexpr u32 kReadPerFrame = 24 * 1024;  // whole tracks arrive in under a second

static int sContext = MUSIC_NONE;
static int sForced = -1;  // Beat Slice's track, in place of the Game Music choice
static port::AssetFile* sLoadFile;
static u32 sLoadDone;

#if FS_OGG
// Recorded tracks (the Shop's) are Ogg Vorbis on this port, at full quality and in stereo. The file
// arrives a piece per frame, then decodes a piece per frame, so a new track never stalls a frame.
static constexpr u32 kOggReadPerFrame = 256 * 1024;
// Fast until the track can start (a third of a second of music a frame), then a steady twelfth of a second,
// about four times as fast as it plays at 60 frames a second. Decoding flat out for the first seconds of every
// track took enough of a phone's time that its sound broke up.
static constexpr int kOggFramesPerStep = 16384, kOggFramesPlaying = 4096;
static u8* sOgg;
static u32 sOggSize;
static songdec::Decoder* sOggDec;
static u32 sOggDecoded;

static void oggDrop() {
	if (sOggDec) songdec::close(sOggDec);
	sOggDec = nullptr;
	free(sOgg);
	sOgg = nullptr;
	sOggSize = 0;
}

// The whole file is here: check it, then make room for all of its samples.
static void oggStartDecode() {
	int ch = 0, rate = 0;
	unsigned frames = 0;
	sOggDec = songdec::open(sOgg, (int)sOggSize, &ch, &rate, &frames);
	if (!sOggDec || ch < 1 || ch > 2 || rate < 8000 || rate > 96000 || frames == 0 || frames > (unsigned)rate * 600) {
		fprintf(stderr, "[audio] skipping a track that can't be decoded (track %d, size %u, ch %d, rate %d, frames %u)\n", sCurrent, sOggSize, ch, rate, frames);
		oggDrop();
		sCurrent = MUSIC_NONE;
		return;
	}
	sMusicClip.samples = frames;
	sMusicClip.rate = (u32)rate;
	sMusicClip.channels = (u32)ch;
	sMusicClip.pcm = audioport::alloc(frames * ch * 2);
	sOggDecoded = 0;
	if (!sMusicClip.pcm) {
		oggDrop();
		sCurrent = MUSIC_NONE;
	}
}
#endif


// Auto shuffles: a track plays to its end, then another the player owns, never the same one twice
// in a row. Zen keeps to the calm tracks. The shuffle's track carries on from menu to menu.
// Short loopable tracks loop a few times (3 plays total) before advancing; full-length songs play once.
static bool sAutoPick;     // the playing track came from Auto's shuffle
static int sAutoLoopsRemaining = 0;
static int sAutoContext = MUSIC_NONE;
static u32 sShuffle = 0x9E3779B9u;

bool isSongTrack(int track) {
	// NickBin songs (14..21) and user-imported custom tracks (>= kTrackCount) are full-length songs.
	if (track >= 14 && track <= 21) return true;
	if (track >= kTrackCount) return true;
	return false;
}

static bool calmTrack(int t) { return t == 0 || (t >= 2 && t <= 7); }

static bool inAutoPool(int context, int t) {
	if (t < 0 || t >= kTrackCount || !trackUnlocked(t) || trackBoss(t) >= 0) return false;
	return context != MUSIC_ZEN || calmTrack(t);
}

static bool isRadioFav(int t) {
	if (t < 0 || t >= 128) return false;
	return (gSave.radioFavs[t >> 6] & (1ull << (t & 63))) != 0;
}

static int pickAuto(int context, int avoid) {
	int favPool[kTrackCount + kCustomSongsMax], favN = 0;
	int pool[kTrackCount], n = 0;
	for (int t = 0; t < kTrackCount; t++) {
		if (t != avoid && inAutoPool(context, t)) {
			pool[n++] = t;
			if (isRadioFav(t)) favPool[favN++] = t;
		}
	}
#if PORT_CUSTOM_MUSIC
	const int total = trackCount();
	for (int t = kTrackCount; t < total; t++) {
		if (t != avoid && isRadioFav(t)) favPool[favN++] = t;
	}
#endif
	sShuffle = sShuffle * 1664525u + 1013904223u + (u32)(sClock * 1000);
	if (favN > 0) return favPool[(sShuffle >> 8) % favN];
	if (n == 0) return inAutoPool(context, avoid) ? avoid : kAutoTrack[context];
	return pool[(sShuffle >> 8) % n];
}

static int resolveTrack(int context, bool* autoPick) {
	*autoPick = false;
	if (context == MUSIC_NONE) return -1;
	if (context == MUSIC_PLAY && sForced >= 0) return sForced;
	u8 choice = context == MUSIC_MENU ? gSave.menuTrack : gSave.gameTrack;
#if PORT_CUSTOM_MUSIC
	// A custom song chosen in Options: the folder is read the first time one is asked for.
	static bool scanned = false;
	if (choice > kTrackCount && !scanned) {
		scanned = true;
		if (custom::count() == 0) custom::scan();
	}
#endif
	// A song that has left the Custom Music folder plays as Auto, keeping the choice in case it comes back.
	if (choice > 0 && choice - 1 < trackCount()) return choice - 1;
	*autoPick = true;
	if (sAutoPick && inAutoPool(context, sCurrent)) return sCurrent;
	return pickAuto(context, sCurrent);
}


static float level(u8 slider) { return slider / 100.0f; }

static constexpr u32 kPackedClip = 0x32415346;  // "FSA2": a 3DS song, packed with IMA ADPCM (adpcm.h)
static u32 sLoadPacked;                         // file bytes of a packed song being read, 0 for plain samples

static port::AssetFile* openClip(const char* name, u32 head[3]) {
	char path[64];
	snprintf(path, sizeof path, "audio/%s.pcm", name);
	port::AssetFile* f = port::assetOpen(path);
	if (!f) {
		fprintf(stderr, "[audio] missing %s\n", path);
		return nullptr;
	}
	// A clip with a bad header is skipped on its own, so one broken file can't stall or flood the mix:
	// a sample rate of 0 would never finish, and a huge length would eat the memory every sound shares.
	if (port::assetRead(head, 12, f) != 12 || (head[0] != 0x31415346 && head[0] != kPackedClip) ||  // "FSA1"
	    head[1] == 0 || head[1] > 48000u * 600 || head[2] < 8000 || head[2] > 96000) {
		fprintf(stderr, "[audio] skipping %s: bad header\n", path);
		port::assetClose(f);
		return nullptr;
	}
	return f;
}

// How far a new combo sound drops for the combo sounds still ringing, keeping their sum about level.
static float comboStack() {
	float ringing = 0;
	for (const Live& l : sLive) {
		const float age = sClock - l.born;
		if (l.combo && age < l.length) {
			const float left = 1.0f - age / l.length;
			ringing += left * left;
		}
	}
	const float drop = 1.0f / sqrtf(1.0f + ringing);
	return drop < kComboMinStack ? kComboMinStack : drop;
}

static bool loadClip(Clip& c, const char* name, bool trim = false) {
	u32 head[3];
	port::AssetFile* f = openClip(name, head);
	if (!f) return false;
	c.samples = head[1];
	c.rate = head[2];
	c.pcm = audioport::alloc(c.samples * 2);
	bool ok = c.pcm && port::assetRead(c.pcm, c.samples * 2, f) == c.samples * 2;
	if (ok) {
		if (trim) trimLeadIn(c);
		audioport::ready(c.pcm, c.samples * 2);
	} else if (c.pcm) {
		audioport::release(c.pcm);
		c.pcm = nullptr;
	}
	port::assetClose(f);
	return ok;
}

bool init() {
	sReady = audioport::init();
	return sReady;
}

int loadStepCount() { return SFX_COUNT + 1; }

void loadStep(int i) {
	if (!sReady) return;
	// A clip that fails to load only silences that clip, never the whole game.
	if (i < SFX_COUNT) {
		if (loadClip(sSfx[i], kSfxFiles[i], true)) measureClip(i, sSfx[i]);
	}
	else loadClip(sFuse, "fuse");
}

void shutdown() {
	if (sReady) audioport::shutdown();
	for (auto& c : sSfx)
		if (c.pcm) audioport::release(c.pcm);
	if (sLoadFile) port::assetClose(sLoadFile);
	sLoadFile = nullptr;
#if FS_OGG
	oggDrop();
#endif
	if (sMusicClip.pcm) audioport::release(sMusicClip.pcm);
	if (sMusicRetired) audioport::release(sMusicRetired);
	if (sFuse.pcm) audioport::release(sFuse.pcm);
	sReady = false;
}

bool available() { return sReady; }
bool loaded(Sfx s) { return s >= 0 && s < SFX_COUNT && sSfx[s].pcm; }

// The track's file is in the game's files with a good header (the Lab checks every boss track this way).
bool trackFileThere(int track) {
	if (track < 0 || track >= kTrackCount) return false;
#if FS_OGG
	{
		char path[64];
		snprintf(path, sizeof path, "audio/%s.ogg", kTrackFiles[track]);
		if (port::AssetFile* ogg = port::assetOpen(path)) {
			port::assetClose(ogg);
			return true;
		}
	}
#endif
	u32 head[3];
	port::AssetFile* f = openClip(kTrackFiles[track], head);
	if (!f) return false;
	port::assetClose(f);
	return true;
}

void click(float volume) {
	u8 saved = gSave.sfx;
	gSave.sfx = gSave.menuSfx;
	play(SFX_CLICK, volume);
	gSave.sfx = saved;
}

// A track starts as soon as its first half second is in, and the rest keeps arriving while it plays,
// many times faster than it is heard. Waiting for all of it was a delay of several seconds.
static constexpr float kStartAhead = 0.5f;
static bool sStarted;      // the mixer has the current track
static float sStartedAt;
static bool sLoop = true;  // a chosen track loops; Auto's shuffle moves on at the end instead
// Boss fights: the room's music fades out, the boss track loops, and afterwards the room's music fades
// back in from where it was. Only one track is ever in memory, so the room's track is read in again.
enum BossStage { BOSS_OFF, BOSS_FADING, BOSS_GAP, BOSS_PLAYING, BOSS_LEAVING, BOSS_RETURNING };
static int sBossStage = BOSS_OFF;
static int sBossTrack = -1, sResumeTrack = -1;
static bool sResumeAuto;
static float sResumeAt;     // seconds into the room's track when the fight took over
static float sBossT;
static float sBossFade = 1;  // on top of the Music slider while the music changes hands
static float sBossWait;      // how long the fade back in has waited for the room's track
static float sSeekSec;       // the next track starts this far in, once that much of it is here
static constexpr float kBossFadeOut = 1.0f, kBossGap = 0.6f, kBossLeave = 0.7f, kBossReturn = 1.2f;
static void bossTick(float dt);
static void bossCancel();
static float sAskedAt;  // when the current track was asked for, for the test log

static void startMixer(u32 avail) {
	DLOG("[audio] track %d plays %.0f ms after it was asked for (%s)\n", sCurrent, (sClock - sAskedAt) * 1000, sAutoPick ? "shuffle" : "loops");
#ifdef TEST_SHORTMUSIC
	if (sMusicClip.samples > sMusicClip.rate * 6) sMusicClip.samples = sMusicClip.rate * 6;  // test builds: see Auto move on quickly
#endif
	refreshVolumes();
	audioport::musicStart(sMusicClip, sLoop);
	if (sSeekSec > 0 && sMusicClip.rate > 0 && sMusicClip.samples > 0) audioport::musicSeek((u32)(sSeekSec * sMusicClip.rate) % sMusicClip.samples);
	sSeekSec = 0;
	audioport::musicAvail(sMusicClip.pcm, avail, sMusicClip.samples);
	sStarted = true;
	sStartedAt = sClock;
}

static float sCustomEnv = 0.16f;

void normalizeCustomPcm(s16* pcm, u32 fromFrame, u32 avail, u32 ch, u32 rate, bool reset) {
	if (reset || fromFrame == 0) sCustomEnv = 0.16f;
	if (!pcm || avail <= fromFrame || ch == 0) return;
	// Streaming loudness normalizer (~-14 LUFS, target RMS ~0.16) + soft peak limiter (0.88 ceiling).
	// Fast attack (~12ms), slow release (~450ms) so bassy drops stay controlled without pumping.
	const float targetRms = 0.16f;
	const float atk = rate > 0 ? 1.0f - expf(-1.0f / (rate * 0.012f)) : 0.002f;
	const float rel = rate > 0 ? 1.0f - expf(-1.0f / (rate * 0.450f)) : 0.0001f;
	float env = sCustomEnv;
	for (u32 f = fromFrame; f < avail; f++) {
		float sq = 0.0f;
		for (u32 c = 0; c < ch; c++) {
			const float s = pcm[f * ch + c] / 32768.0f;
			sq += s * s;
		}
		const float rms = sqrtf(sq / ch);
		env += (rms > env ? atk : rel) * (rms - env);
		float gain = targetRms / (env > 0.02f ? env : 0.02f);
		if (gain > 1.25f) gain = 1.25f;
		for (u32 c = 0; c < ch; c++) {
			const float x = (pcm[f * ch + c] / 32768.0f) * gain;
			float y = x;
			const float ax = fabsf(x);
			if (ax > 0.70f) {
				const float over = (ax - 0.70f) / 0.18f;
				const float lim = 0.70f + 0.18f * tanhf(over);
				y = x < 0.0f ? -lim : lim;
			}
			const int v = (int)(y * 32767.0f);
			pcm[f * ch + c] = (s16)(v > 32767 ? 32767 : (v < -32768 ? -32768 : v));
		}
	}
	sCustomEnv = env;
}

// More of the track is here: hand it over, and start the track once there is enough.
static void arrived(u32 fromFrame, u32 avail) {
	if (avail > fromFrame) {
		if (sCurrent >= kTrackCount)
			normalizeCustomPcm(sMusicClip.pcm, fromFrame, avail, sMusicClip.channels, sMusicClip.rate);
		audioport::ready(sMusicClip.pcm + fromFrame * sMusicClip.channels, (avail - fromFrame) * sMusicClip.channels * 2);
	}
	if (sStarted) audioport::musicAvail(sMusicClip.pcm, avail, sMusicClip.samples);
	else if (avail >= sMusicClip.samples || (!PORT_3DS && avail >= sMusicClip.rate * (kStartAhead + sSeekSec))) startMixer(avail);  // the 3DS waits for all of it
}

// Loading broke off part way: whatever had started stops, and the track is let go.
static void loadFailed() {
	if (sStarted) audioport::musicStop();
	sStarted = false;
	if (sMusicClip.pcm) audioport::release(sMusicClip.pcm);
	sMusicClip.pcm = nullptr;
	sCurrent = MUSIC_NONE;
}

static bool loading() {
#if FS_OGG
	if (sOgg || sOggDec) return true;
#endif
	return sLoadFile != nullptr;
}

// How much of the current track is in so far.
static u32 loadedFrames() {
#if FS_OGG
	if (sOgg) return 0;
	if (sOggDec) return sOggDecoded;
#endif
	if (sLoadFile) return sLoadDone / (sMusicClip.channels * 2);
	return sMusicClip.samples;
}

static void autoNext();

void update(float dt) {
	sClock += dt;
#ifdef TEST_LOUD
	// A worst case for measuring the mix: a big combo and a full swipe of cuts, again and again.
	static float loudNext = 5;
	static int loudCount;
	if (sClock >= loudNext) {
		loudNext += 1.2f;
		play(++loudCount & 1 ? SFX_COMBO8 : SFX_COMBO10);
		for (int i = 0; i < 6; i++) play((Sfx)(SFX_CRISP0 + i), 0.95f, (i - 3) * 0.2f);
		play(SFX_SWISH0, 0.5f);
	}
#endif
#if FS_OGG
	if (sLoadFile && sOgg) {
		u32 left = sOggSize - sLoadDone;
		u32 want = left < kOggReadPerFrame ? left : kOggReadPerFrame;
		size_t got = port::assetRead(sOgg + sLoadDone, want, sLoadFile);
		sLoadDone += got;
		if (sLoadDone >= sOggSize) {
			port::assetClose(sLoadFile);
			sLoadFile = nullptr;
			oggStartDecode();
		} else if (got == 0) {
			fprintf(stderr, "[audio] short ogg read %u/%u (track %d)\n", sLoadDone, sOggSize, sCurrent);
			port::assetClose(sLoadFile);
			sLoadFile = nullptr;
			oggDrop();
			sCurrent = MUSIC_NONE;
		}
	} else if (sOggDec) {
		const u32 from = sOggDecoded;
		u32 left = sMusicClip.samples - sOggDecoded;
		const int step = sStarted ? kOggFramesPlaying : kOggFramesPerStep;
		int want = left < (u32)step ? (int)left : step;
		int got = songdec::read(sOggDec, sMusicClip.pcm + sOggDecoded * sMusicClip.channels, (int)sMusicClip.channels, want);
		if (got > 0) sOggDecoded += (u32)got;
		if (got <= 0 || sOggDecoded >= sMusicClip.samples) {
			// The stream's own length can be a touch longer than what decodes: play what is there.
			sMusicClip.samples = sOggDecoded;
			oggDrop();
			if (sMusicClip.samples > 0) arrived(from, sMusicClip.samples);
			else loadFailed();
		} else {
			arrived(from, sOggDecoded);
		}
	} else
#endif
	if (sLoadFile) {
		const u32 frameBytes = sMusicClip.channels * 2, from = sLoadDone / frameBytes;
#if PORT_3DS
		// A cartridge read can take longer than a whole frame, so the 3DS reads music on a background thread
		// that runs while the game waits for the screen, and the track starts playing as soon as enough is in.
		const u32 total = sMusicClip.samples * frameBytes;
		port::streamStart(sLoadFile, sMusicClip.pcm, total, sLoadPacked);
		const long done = port::streamDone(sLoadFile);
		if (done < 0) {
			port::assetClose(sLoadFile);
			sLoadFile = nullptr;
			loadFailed();
		} else {
			sLoadDone = (u32)done;
			if (sLoadDone >= total) {
				port::assetClose(sLoadFile);
				sLoadFile = nullptr;
				arrived(from, sMusicClip.samples);
			} else {
				arrived(from, sLoadDone / frameBytes);
			}
		}
	}
#else
		const u32 total = sMusicClip.samples * frameBytes;
		u32 left = total - sLoadDone;
		u32 want = left < kReadPerFrame ? left : kReadPerFrame;
		size_t got = port::assetRead((u8*)sMusicClip.pcm + sLoadDone, want, sLoadFile);
		sLoadDone += got;
		if (sLoadDone >= total) {
			port::assetClose(sLoadFile);
			sLoadFile = nullptr;
			arrived(from, sMusicClip.samples);
		} else if (got == 0) {
			fprintf(stderr, "[audio] short pcm read %u/%u (track %d)\n", sLoadDone, total, sCurrent);
			port::assetClose(sLoadFile);
			sLoadFile = nullptr;
			loadFailed();
		} else {
			arrived(from, sLoadDone / frameBytes);
		}
	}
#endif
	// A track that has played to its end: Auto loops loopable tracks a couple of times before advancing;
	// full-length songs move straight on to the next track. Anything else loops continuously.
	if (sStarted && !loading() && sClock - sStartedAt > 1.0f && audioport::musicTime() < 0) {
		if (sAutoPick) {
			if (sAutoLoopsRemaining > 0) {
				sAutoLoopsRemaining--;
				startMixer(sMusicClip.samples);
			} else {
				autoNext();
			}
		} else {
			startMixer(sMusicClip.samples);
		}
	}
	bossTick(dt);
	if (sMusicRetired && --sMusicRetiredFrames <= 0) {
		audioport::release(sMusicRetired);
		sMusicRetired = nullptr;
	}
}

// Sound Captions: words for the sounds that tell you something. Shown even with the sound turned off.
static const char* captionFor(Sfx s) {
	switch (s) {
		case SFX_BOOM: return "Boom!";
		case SFX_COMBO3: case SFX_COMBO4: case SFX_COMBO5: case SFX_COMBO6: case SFX_COMBO8: case SFX_COMBO10: return "Combo!";
		case SFX_STRIKE: return "Missed!";
		case SFX_POWER: return "Power-up!";
		case SFX_FREEZE: return "Freeze!";
		case SFX_FEVER: return "Frenzy!";
		case SFX_GOLD: return "Gold!";
		case SFX_COIN: return "Coin!";
		case SFX_PLINK: return "Plink!";
		case SFX_SHOPBELL: return "Ding-a-ling!";
		case SFX_FINALE_RISE: return "Big fruit!";
		case SFX_FINALE_BURST: return "Burst!";
		case SFX_LAUGH: return "Ha ha ha!";
		case SFX_CHUCKLE: return "Ho ho!";
		case SFX_TRAIN_WHISTLE: return "Choo choo!";
		case SFX_BUBBLES: return "Bubbles!";
		default: return nullptr;
	}
}

void play(Sfx s, float volume, float pan, float pitch) {
	if (const char* words = captionFor(s)) showCaption(words);
	if (!sReady || gSave.sfx == 0) return;
	const Clip& clip = sSfx[s];
	if (!clip.pcm) return;
	if (!(pitch > 0.05f)) pitch = 1.0f;  // also catches NaN
	const bool combo = isCombo(s);
	float full = combo ? volume * comboStack() * kComboLoud / fmaxf(sClipLoud[s], 1e-3f) : volume * kSfxGain * clipTrim(s);
	if (!isfinite(full) || full <= 0) return;
	float v = full * makeRoom(s, full, clip.samples / ((float)clip.rate * pitch), combo ? kComboMinShare : kMinShare) * level(gSave.sfx);
	audioport::playSfx(clip, v * clampf(1.0f - pan, 0.0f, 1.0f), v * clampf(1.0f + pan, 0.0f, 1.0f), (float)clip.rate * pitch);
}

// The music's share of the mix at full slider. The songs all sit at -19 LUFS, so this puts music at about
// -21 LUFS, with its peaks still inside the room the sound effects leave (kMaxPeak).
static constexpr float kMusicGain = 0.8f;
static float sPreviewFade = 1.0f;

void previewFade(float level) {
	sPreviewFade = clampf(level, 0.0f, 1.0f);
	refreshVolumes();
}

void refreshVolumes() {
	if (!sReady) return;
	audioport::musicVolume(kMusicGain * level(gSave.music) * sPreviewFade * sBossFade);
}

#if PORT_CUSTOM_MUSIC
// Reads a little-endian number from a WAV header.
static u32 le(const u8* p, int n) {
	u32 v = 0;
	for (int i = n - 1; i >= 0; i--) v = v << 8 | p[i];
	return v;
}

// A player's song: Ogg arrives and decodes like the Shop's tracks; a 16-bit WAV streams straight in.
static void startCustom(int song) {
	port::AssetFile* f = port::fileOpen(custom::path(song));
	if (!f) return;
	if (!custom::isWav(song)) {
		long size = port::assetSize(f);
		if (size > 0 && size < 64L * 1024 * 1024 && (sOgg = (u8*)malloc((size_t)size))) {
			sOggSize = (u32)size;
			sLoadFile = f;
			sLoadDone = 0;
			return;
		}
		port::assetClose(f);
		return;
	}
	// The header, chunk by chunk, up to the samples.
	u8 h[64];
	u32 ch = 0, rate = 0, bits = 0, bytes = 0;
	bool ok = port::assetRead(h, 12, f) == 12 && memcmp(h, "RIFF", 4) == 0 && memcmp(h + 8, "WAVE", 4) == 0;
	while (ok) {
		if (port::assetRead(h, 8, f) != 8) {
			ok = false;
			break;
		}
		u32 len = le(h + 4, 4);
		if (memcmp(h, "data", 4) == 0) {
			bytes = len;
			break;
		}
		while (len > 0 && ok) {  // the format, or a chunk the game doesn't need
			u32 n = len < sizeof h ? len : (u32)sizeof h;
			ok = port::assetRead(h, n, f) == n;
			if (ok && rate == 0 && n >= 16 && len >= 16 && (le(h, 2) == 1 || le(h, 2) == 0xFFFE)) {
				ch = le(h + 2, 2);
				rate = le(h + 4, 4);
				bits = le(h + 14, 2);
			}
			len -= n;
		}
		if (ok && (len & 1)) ok = port::assetRead(h, 1, f) == 1;
	}
	if (!ok || bits != 16 || ch < 1 || ch > 2 || rate < 8000 || rate > 96000 || bytes < ch * 2 || bytes / (ch * 2) > rate * 600) {
		fprintf(stderr, "[audio] a custom song isn't a 16-bit WAV the game can play\n");
		port::assetClose(f);
		return;
	}
	sMusicClip.samples = bytes / (ch * 2);
	sMusicClip.rate = rate;
	sMusicClip.channels = ch;
	sMusicClip.pcm = audioport::alloc(sMusicClip.samples * ch * 2);
	if (!sMusicClip.pcm) {
		port::assetClose(f);
		return;
	}
	sLoadFile = f;
	sLoadDone = 0;
}
#endif

static void startTrack(int track, bool autoPick = false, int context = MUSIC_NONE) {
	// The same track again keeps playing; at its end it loops or moves on as asked now.
	sAutoPick = autoPick;
	sAutoContext = context;
	sLoop = !autoPick;
	DLOG("[audio] asked for track %d (now %d)\n", track, sCurrent);
	if (!sReady || track == sCurrent) return;
	sAutoLoopsRemaining = isSongTrack(track) ? 0 : 2;
	sCurrent = track;
	sAskedAt = sClock;
	sStarted = false;
	audioport::musicStop();
#if FS_OGG
	if (sOgg || sOggDec) {
		// Still arriving or decoding, so the mixer never saw this one.
		oggDrop();
		if (sLoadFile) port::assetClose(sLoadFile);
		sLoadFile = nullptr;
		if (sMusicClip.pcm) audioport::release(sMusicClip.pcm);
		sMusicClip.pcm = nullptr;
	}
#endif
	if (sLoadFile) {
		// Still arriving, so the hardware never saw this one.
		port::assetClose(sLoadFile);
		sLoadFile = nullptr;
#if FS_OGG
		if (sOgg || sOggDec) oggDrop();
#endif
		if (sMusicClip.pcm) audioport::release(sMusicClip.pcm);
		sMusicClip.pcm = nullptr;
	}
	if (sMusicClip.pcm) {
		if (sMusicRetired) {
			audioport::settle();  // two swaps in a row: let the hardware finish with the older one
			audioport::release(sMusicRetired);
		}
		sMusicRetired = sMusicClip.pcm;
		sMusicRetiredFrames = 6;
		sMusicClip.pcm = nullptr;
	}
	if (track < 0 && track != -2) return;
#if PORT_CUSTOM_MUSIC
	if (track >= kTrackCount) {
		startCustom(track - kTrackCount);
		return;
	}
#endif
	if (track >= kTrackCount) return;
	const char* trackFile = track == -2 ? "music_tension" : kTrackFiles[track];
#if FS_OGG
	{
		char path[64];
		snprintf(path, sizeof path, "audio/%s.ogg", trackFile);
		if (port::AssetFile* ogg = port::assetOpen(path)) {
			long size = port::assetSize(ogg);
			if (size > 0 && size < 32L * 1024 * 1024 && (sOgg = (u8*)malloc((size_t)size))) {
				sOggSize = (u32)size;
				sLoadFile = ogg;
				sLoadDone = 0;
				return;
			}
			fprintf(stderr, "[audio] failed to stage %s (size=%ld)\n", path, size);
			port::assetClose(ogg);
		}
	}
#endif
	u32 head[3];
	port::AssetFile* f = openClip(trackFile, head);
	if (!f) return;
	sMusicClip.samples = head[1];
	sMusicClip.rate = head[2];
	sMusicClip.channels = 1;
	sLoadPacked = head[0] == kPackedClip ? adpcmFileBytes(sMusicClip.samples) : 0;
	sMusicClip.pcm = audioport::alloc(sMusicClip.samples * 2 + (sLoadPacked ? kAdpcmRoom : 0));
	if (!sMusicClip.pcm) {
		port::assetClose(f);
		return;
	}
	sLoadFile = f;
	sLoadDone = 0;
}

static void startFor(int context) {
	bool autoPick;
	const int track = resolveTrack(context, &autoPick);
	startTrack(track, autoPick, context);
}

// The shuffle's track has ended: on to another.
static void autoNext() {
	const int next = pickAuto(sAutoContext, sCurrent);
	if (next == sCurrent) {
		sAutoLoopsRemaining = isSongTrack(sCurrent) ? 0 : 2;
		startMixer(sMusicClip.samples);
	} else {
		startTrack(next, true, sAutoContext);
	}
}

void music(Music m) {
	bossCancel();
	sContext = m;
	sForced = -1;
	startFor(m);
}

void preview(Music m) {
	if (sBossStage != BOSS_OFF) return;
	startFor(m);
}

void musicBeat(int track) {
	if (track < 0 || track >= trackCount()) return;
	bossCancel();
	sContext = MUSIC_PLAY;
	sForced = track;
	if (!sReady) return;
	if (track == sCurrent && sStarted) {
		// Already here: back to its first beat.
		sAutoPick = false;
		sLoop = true;
		audioport::musicStop();
		startMixer(loadedFrames());
		return;
	}
	startTrack(track, false, MUSIC_PLAY);  // it starts from the top as soon as its start is in
}

static void bossCancel() {
	sBossStage = BOSS_OFF;
	sSeekSec = 0;
	if (sBossFade != 1) {
		sBossFade = 1;
		refreshVolumes();
	}
}

void bossMusic(int track) {
	if (!sReady || track < 0 || track >= trackCount()) return;
	fprintf(stderr, "[audio] boss track %d requested (stage=%d)\n", track, sBossStage);
	sBossTrack = track;
	if (sBossStage == BOSS_PLAYING) {
		startTrack(track, false, sContext);
		return;
	}
	if (sBossStage == BOSS_OFF || sBossStage == BOSS_RETURNING) {
		sBossStage = BOSS_FADING;
		sBossT = 0;
	}
}

void bossMusicEnd() {
	if (sBossStage == BOSS_OFF || sBossStage == BOSS_LEAVING || sBossStage == BOSS_RETURNING) return;
	if (sBossStage == BOSS_FADING) {
		// The fight was over before the room's music had gone: it simply comes back up.
		sBossStage = BOSS_RETURNING;
		sBossT = sBossFade * kBossReturn;
		return;
	}
	sBossStage = BOSS_LEAVING;
	sBossT = 0;
}

void tensionMusic(bool on) {
	if (!sReady) return;
	bossCancel();
	if (on) {
		sSeekSec = 0;
		sLoop = true;
		startTrack(-2, false, sContext);
	} else {
		startTrack(-1, false, sContext);
	}
}

bool bossMusicOn() { return sBossStage != BOSS_OFF; }

static void bossTick(float dt) {
	if (sBossStage == BOSS_OFF) return;
	sBossT += dt;
	switch (sBossStage) {
		case BOSS_FADING:
			sBossFade = clampf(1 - sBossT / kBossFadeOut, 0, 1);
			if (sBossT >= kBossFadeOut) {
				// Where the room's music was, then quiet while the boss's intro sound plays.
				sResumeTrack = sCurrent;
				sResumeAuto = sAutoPick;
				const float at = musicTime();
				sResumeAt = at > 0 ? at : 0;
				startTrack(-1);
				sBossStage = BOSS_GAP;
				sBossT = 0;
			}
			break;
		case BOSS_GAP:
			if (sBossT >= kBossGap) {
				sBossFade = 1;
				startTrack(sBossTrack, false, sContext);
				sBossStage = BOSS_PLAYING;
			}
			break;
		case BOSS_LEAVING:
			sBossFade = clampf(1 - sBossT / kBossLeave, 0, 1);
			if (sBossT >= kBossLeave) {
				sBossFade = 0;
				sSeekSec = sResumeAt;
				if (sResumeTrack >= 0) startTrack(sResumeTrack, sResumeAuto, sContext);
				else startFor(sContext);
				sBossStage = BOSS_RETURNING;
				sBossT = 0;
				sBossWait = 0;
			}
			break;
		case BOSS_RETURNING:
			// The fade in waits for the track to be playing again, or gives up waiting after 3 seconds. The wait has
			// its own clock: holding sBossT at 0 alone would wait for ever on a track that never arrives.
			sBossWait += dt;
			if (!sStarted && sBossWait < 3 && sCurrent >= 0) sBossT = 0;
			sBossFade = clampf(sBossT / kBossReturn, 0, 1);
			if (sBossT >= kBossReturn) {
				sBossFade = 1;
				sBossStage = BOSS_OFF;
			}
			break;
	}
	refreshVolumes();
}

int currentTrack() { return sCurrent; }
bool musicPending() { return sReady && sCurrent >= 0 && !sStarted; }

float musicTime() {
	if (!sReady || !sMusicClip.pcm || !sStarted) return -1;
	return audioport::musicTime();
}

int trackCount() {
#if PORT_CUSTOM_MUSIC
	return kTrackCount + custom::count();
#else
	return kTrackCount;
#endif
}

float trackBeat(int track) {
#if PORT_CUSTOM_MUSIC
	float bpm, first;
	if (track >= kTrackCount && custom::beat(track - kTrackCount, &bpm, &first)) return 60.0f / bpm;
#endif
	return 60.0f / kTrackBpm[track >= 0 && track < kTrackCount ? track : 1];
}

bool trackHasBeat(int track) {
	if (track >= 0 && track < kTrackCount) return kTrackBpm[track] > 0;
#if PORT_CUSTOM_MUSIC
	float bpm, first;
	return track >= kTrackCount && custom::beat(track - kTrackCount, &bpm, &first);
#else
	return false;
#endif
}

float trackFirst(int track) {
#if PORT_CUSTOM_MUSIC
	float bpm, first;
	if (track >= kTrackCount && custom::beat(track - kTrackCount, &bpm, &first)) return first;
#endif
	(void)track;
	return 0;
}

float musicLength() {
	if (!sReady || !sMusicClip.pcm || sLoadFile || sMusicClip.rate == 0) return -1;
#if FS_OGG
	if (sOgg || sOggDec) return -1;
#endif
	return (float)sMusicClip.samples / sMusicClip.rate;
}

void reapply() {
	if (sBossStage != BOSS_OFF) {
		if (!gSave.bossMusic) bossMusicEnd();
		else refreshVolumes();
		return;
	}
	startFor(sContext);
}

static float sMusicSpeedNow = 1.0f;

void musicSpeed(float factor) {
	if (!sReady || factor == sMusicSpeedNow) return;
	sMusicSpeedNow = factor;
	audioport::musicRate(factor);
}

float currentMusicSpeed() { return sMusicSpeedNow; }

void playRadioTrack(int track) {
	if (!sReady || track < 0 || track >= trackCount()) return;
	if (sBossStage != BOSS_OFF) bossCancel();
	if (sCurrent == track && sStarted) {
		sAutoPick = false;
		sLoop = true;
		return;
	}
	startTrack(track, false, sContext);
}

bool oscSamples(float* out, int count) {
	if (!out || count <= 0) return false;
	for (int i = 0; i < count; i++) out[i] = 0.0f;
	if (!sReady || !sMusicClip.pcm || sMusicClip.samples == 0 || sMusicClip.rate == 0 || !sStarted) return false;
	const float t = audioport::musicTime();
	if (t < 0.0f) return false;
	const u32 ch = sMusicClip.channels >= 2 ? 2 : 1;
	const u32 total = sMusicClip.samples;
	u32 pos = (u32)((u64)(t * (double)sMusicClip.rate) % total);
	// Search forward up to 256 frames for a rising zero-crossing so the waveform locks steadily.
	auto sampleAt = [&](u32 frame) -> float {
		const u32 idx = (frame % total) * ch;
		if (ch == 1) return sMusicClip.pcm[idx] / 32768.0f;
		return (sMusicClip.pcm[idx] + sMusicClip.pcm[idx + 1]) / 65536.0f;
	};
	for (u32 off = 0; off < 256 && total > 2; off++) {
		const float a = sampleAt(pos + off);
		const float b = sampleAt(pos + off + 1);
		if (a <= 0.0f && b > 0.0f) {
			pos = (pos + off) % total;
			break;
		}
	}
	const u32 step = sMusicClip.rate >= 32000 ? 4 : 2;
	float bassSq = 0.0f;
	float lpPre = 0.0f;
	for (u32 i = 0; i < 64; i++) {
		const float s = sampleAt(pos + i * step);
		lpPre += 0.08f * (s - lpPre);
		bassSq += lpPre * lpPre;
	}
	const float bassRms = sqrtf(bassSq / 64.0f);
	const float gain = 1.0f + clampf(bassRms * 2.4f, 0.0f, 1.45f);
	float lp = lpPre;
	for (int i = 0; i < count; i++) {
		const float raw = sampleAt(pos + (u32)i * step);
		lp += 0.08f * (raw - lp);
		const float punch = (raw * 0.72f + lp * 0.55f) * gain;
		out[i] = tanhf(punch * 1.15f);
	}
	return true;
}

void fuse(bool on, float pan) {
	if (!sReady || !sFuse.pcm) return;
	if (on && gSave.sfx > 0) {
		float v = 0.2f * level(gSave.sfx);
		audioport::fuseMix(v * clampf(1.0f - pan, 0.0f, 1.0f), v * clampf(1.0f + pan, 0.0f, 1.0f));
		if (!sFuseOn) {
			audioport::fuseStart(sFuse);
			sFuseOn = true;
		}
	} else if (sFuseOn) {
		audioport::fuseStop();
		sFuseOn = false;
	}
}
}  // namespace audio
