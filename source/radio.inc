// Radio Music Gallery & Live Oscilloscope Visualizer (Milestone B).
// Included from source/main.cpp after topPanel / drawPlank / drawHeader / fitText / shop helpers.

struct RadioEntry {
	int track;      // -1 for Auto (Shuffle), else 0-based track index
	bool isAuto;
	bool isBoss;
	const char* title;
	const char* tags;
};

static bool sRadioGrid = false;
static bool sRadioFavsOnly = false;
static bool sRadioDropOpen = false;
static bool sRadioOsc = false;

static bool radioIsFav(int t) {
	if (t < 0 || t >= 128) return false;
	return (gSave.radioFavs[t >> 6] & (1ull << (t & 63))) != 0;
}
static void radioToggleFav(int t) {
	if (t < 0 || t >= 128) return;
	gSave.radioFavs[t >> 6] ^= (1ull << (t & 63));
	saveWrite();
}
static bool sRadioTyping = false;
static char sRadioQuery[28] = "";
static int sRadioSel = 0;
static int sRadioPreviewIdx = -1;
static float sRadioScroll = 0.0f;
static float sRadioScrollDraw = 0.0f;
static int sRadioPreviewTrack = -2;
static bool sRadioDrag = false;
static int sRadioDragY = 0;
static int sRadioLastX = 0;
static int sRadioLastY = 0;
static bool sRadioMoved = false;

struct OscVizFruit {
	bool on;
	int kind;
	float x, y, vx, vy, rot, vr;
};
struct OscVizHalf {
	bool on;
	int kind;
	int part;
	int sprite;
	float x, y, vx, vy, rot, vr;
};
struct OscVizSlash {
	float x0, y0, x1, y1, t;
};
static OscVizFruit sOscFruits[10];
static OscVizHalf sOscHalves[20];
static OscVizSlash sOscSlashes[6];
static int sOscBeatIdx = -1;
static float sOscSpawnT = 0.0f;
static u32 sOscRng = 0x51A7F00Du;
#if PORT_CUSTOM_MUSIC
static char sRadioNote[96] = "";
static float sRadioNoteT = 0.0f;
#endif

static float oscRandf(float lo, float hi) {
	sOscRng = sOscRng * 1664525u + 1013904223u;
	return lo + ((sOscRng >> 8) / 16777215.0f) * (hi - lo);
}

static void resetRadioOscViz() {
	for (auto& f : sOscFruits) f = {};
	for (auto& h : sOscHalves) h = {};
	for (auto& s : sOscSlashes) s = {};
	sOscBeatIdx = -1;
	sOscSpawnT = 0.0f;
}

static const char* radioTrackTags(int track, bool isBoss) {
	if (isBoss) return "boss fight theme intense shop";
	if (track >= kTrackCount) return "custom user music";
	switch (track) {
		case 0: return "default chill morning orchard";
		case 1: return "default upbeat picnic stroll";
		case 2: return "default calm meadow zen";
		case 3: return "default retro lantern walk";
		case 4: return "default calm water chill";
		case 5: return "default zen garden moss";
		case 6: return "default upbeat breeze bamboo";
		case 7: return "default chill clouds drift";
		default: return "shop regular upbeat arcade";
	}
}

static bool ciContains(const char* hay, const char* needle) {
	if (!needle || !needle[0]) return true;
	if (!hay) return false;
	for (const char* p = hay; *p; p++) {
		const char* a = p;
		const char* b = needle;
		while (*a && *b) {
			char ca = *a >= 'A' && *a <= 'Z' ? (char)(*a + 32) : *a;
			char cb = *b >= 'A' && *b <= 'Z' ? (char)(*b + 32) : *b;
			if (ca != cb) break;
			a++;
			b++;
		}
		if (!*b) return true;
	}
	return false;
}

static int radioBuildList(RadioEntry* out, int cap) {
	int n = 0;
	auto push = [&](const RadioEntry& e) {
		if (n >= cap) return;
		if (sRadioFavsOnly && !e.isAuto && !radioIsFav(e.track)) return;
		if (sRadioQuery[0]) {
			const char* kindTag = e.isAuto ? "auto shuffle" : (e.isBoss ? "boss" : "regular");
			if (!ciContains(e.title, sRadioQuery) && !ciContains(e.tags, sRadioQuery) && !ciContains(kindTag, sRadioQuery))
				return;
		}
		out[n++] = e;
	};
	push({-1, true, false, "Auto (Shuffle)", "auto shuffle random all"});
	for (int t = 0; t < kTrackCount; t++) {
		if (!trackUnlocked(t)) continue;
		const bool boss = trackBoss(t) >= 0;
		push({t, false, boss, kTrackRowNames[t + 1], radioTrackTags(t, boss)});
	}
#if PORT_CUSTOM_MUSIC
	const int total = audio::trackCount();
	for (int t = kTrackCount; t < total; t++) {
		push({t, false, false, custom::name(t - kTrackCount), radioTrackTags(t, false)});
	}
#endif
	return n;
}

static bool radioIsEquipped(const RadioEntry& e) {
	if (e.isAuto) return gSave.menuTrack == 0 && gSave.gameTrack == 0;
	if (e.isBoss) return gSave.bossMusic == (u8)(e.track + 2);
	return gSave.menuTrack == (u8)(e.track + 1) && gSave.gameTrack == (u8)(e.track + 1);
}

static void radioPreviewEntry(const RadioEntry& e) {
	if (e.isAuto) {
		if (sRadioPreviewTrack != -1) {
			sRadioPreviewTrack = -1;
			audio::reapply();
		}
		return;
	}
	if (sRadioPreviewTrack != e.track) {
		sRadioPreviewTrack = e.track;
		audio::playRadioTrack(e.track);
	}
}

static void radioEquipEntry(const RadioEntry& e) {
	if (e.isAuto) {
		gSave.menuTrack = 0;
		gSave.gameTrack = 0;
		gSave.bossMusic = 1;
		sRadioPreviewTrack = -1;
		audio::reapply();
	} else if (e.isBoss) {
		gSave.bossMusic = (u8)(e.track + 2);
		sRadioPreviewTrack = e.track;
		audio::playRadioTrack(e.track);
	} else {
		gSave.menuTrack = (u8)(e.track + 1);
		gSave.gameTrack = (u8)(e.track + 1);
		sRadioPreviewTrack = e.track;
		audio::playRadioTrack(e.track);
	}
	audio::play(SFX_GOLD, 0.55f);
	saveWrite();
}

static void openRadio() {
#if PORT_CUSTOM_MUSIC
	custom::scan();
#endif
	sRadioDropOpen = false;
	sRadioOsc = false;
	resetRadioOscViz();
	sRadioTyping = false;
	sRadioDrag = false;
	sRadioSel = 0;
	sRadioPreviewIdx = -1;
	sRadioScroll = 0.0f;
	sRadioScrollDraw = 0.0f;
	sRadioPreviewTrack = -2;
	RadioEntry list[128];
	const int n = radioBuildList(list, 128);
	for (int i = 0; i < n; i++) {
		if (radioIsEquipped(list[i]) && !list[i].isAuto) {
			sRadioSel = i;
			break;
		}
	}
	goTo(SCREEN_RADIO, 1);
}

static void leaveRadio() {
	if (sRadioTyping) {
		port::textStop();
		sRadioTyping = false;
	}
	sRadioDropOpen = false;
	sRadioOsc = false;
	sRadioPreviewTrack = -2;
	audio::reapply();
	goTo(SCREEN_RECORDS, -1);
}

static int radioClampOsc(int v) { return v < 0 ? 0 : (v > 3 ? 3 : v); }

static void drawOscLive(float x0, float y0, float w, float h, int style, bool fullMode) {
	if (!fullMode) gfx::rect(x0, y0, w, h, rgba(12, 16, 26, 220));
	const u32 gridCol = rgba(255, 255, 255, fullMode ? 22 : 16);
	gfx::rect(x0, y0 + h * 0.5f, w, 1.0f, gridCol);
	for (int gx = 1; gx < 4; gx++) gfx::rect(x0 + w * (gx * 0.25f), y0, 1.0f, h, gridCol);

	static constexpr int kPts = 96;
	float samples[kPts];
	const bool live = audio::oscSamples(samples, kPts);
	const float t = sTime;
	const float cy = y0 + h * 0.5f;
	float sqSum = 0.0f;
	if (live) {
		for (int i = 0; i < kPts; i++) sqSum += samples[i] * samples[i];
	}
	const float rms = live ? clampf(sqrtf(sqSum / kPts) * 1.6f, 0.0f, 1.0f) : 0.0f;
	const float amp = h * (fullMode ? 0.44f : 0.39f);
	float px = x0, py = cy;
	const int bl = oscBloomLevel();
	const bool bloomOn = (style == 3 && bl > 0);
	if (bloomOn) gfx::setAdditive(true);
	for (int i = 0; i < kPts; i++) {
		const float u = (float)i / (kPts - 1);
		const float sx = x0 + 4.0f + (w - 8.0f) * u;
		float v = live ? samples[i] : 0.0f;
		if (!live) v = 0.06f * sinf(u * 12.56f + t * 3.0f);
		const float sy = clampf(cy - v * amp, y0 + 4.0f, y0 + h - 4.0f);
		u32 col = COL_CREAM;
		if (style == 0) {
			float hue = fmodf(u + t * 0.35f, 1.0f);
			if (hue < 0) hue += 1.0f;
			const float r = clampf(fabsf(hue * 6.0f - 3.0f) - 1.0f, 0.0f, 1.0f);
			const float g = clampf(2.0f - fabsf(hue * 6.0f - 2.0f), 0.0f, 1.0f);
			const float b = clampf(2.0f - fabsf(hue * 6.0f - 4.0f), 0.0f, 1.0f);
			col = rgba((u8)(r * 255), (u8)(g * 255), (u8)(b * 255), 255);
		} else if (style == 1) {
			col = rgba(248, 250, 255, 255);
		} else if (style == 2) {
			col = rgba(96, 245, 132, 255);
		} else {
			col = bl >= 2 ? rgba(136, 218, 255, 255) : rgba(92, 188, 255, 255);
		}
		if (i > 0) {
			const float punchW = 1.1f * rms;
			if (style == 3 && bl >= 2)
				appSeg(px, py, sx, sy, (fullMode ? 14.0f : 9.5f) + punchW * 2.5f, rgba(48, 130, 255, (u8)(52 + rms * 36.0f)));
			if (style == 3 && bl >= 1)
				appSeg(px, py, sx, sy, (fullMode ? 7.5f : 5.2f) + punchW * 1.5f, rgba(64, 150, 255, (u8)((bl >= 2 ? 115 : 75) + rms * 40.0f)));
			appSeg(px, py, sx, sy, (fullMode ? 2.6f : 2.0f) + punchW, col);
		}
		px = sx;
		py = sy;
	}
	if (bloomOn) gfx::setAdditive(false);
}

static void updateRadioOscViz(float dt, float w, float h) {
	const int cur = audio::currentTrack();
	float beat = (cur >= 0) ? audio::trackBeat(cur) : 0.5f;
	if (beat < 0.22f || beat > 2.0f) beat = 0.5f;
	const float musicT = audio::musicTime();
	const float clk = (musicT >= 0.0f) ? musicT : sTime;
	const int beatNow = (int)(clk / beat);
	const bool beatHit = (beatNow != sOscBeatIdx);
	if (beatHit) sOscBeatIdx = beatNow;

	int activeWhole = 0;
	for (const auto& f : sOscFruits) if (f.on) activeWhole++;
	sOscSpawnT -= dt;
	if (((beatHit && (beatNow & 1) == 0) || sOscSpawnT <= 0.0f) && activeWhole < 3) {
		sOscSpawnT = beat * 1.8f;
		for (auto& f : sOscFruits) {
			if (f.on) continue;
			f.on = true;
			f.kind = (int)(sOscRng % 11);
			sOscRng = sOscRng * 1664525u + 1013904223u;
			f.x = oscRandf(w * 0.18f, w * 0.82f);
			f.y = h + 22.0f;
			f.vx = (w * 0.5f - f.x) * oscRandf(0.22f, 0.48f);
			f.vy = -sqrtf(2.0f * 360.0f * oscRandf(h * 0.54f, h * 0.78f));
			f.rot = oscRandf(0.0f, 6.28f);
			f.vr = oscRandf(-3.0f, 3.0f);
			break;
		}
	}

	const float grav = 360.0f;
	for (auto& f : sOscFruits) {
		if (!f.on) continue;
		f.x += f.vx * dt;
		f.y += f.vy * dt;
		f.vy += grav * dt;
		f.rot += f.vr * dt;
		if (f.y > h + 36.0f && f.vy > 0.0f) f.on = false;
	}

	if (beatHit) {
		int best = -1;
		float bestDist = 1e9f;
		for (int i = 0; i < 10; i++) {
			if (!sOscFruits[i].on || sOscFruits[i].y > h * 0.82f) continue;
			const float d = fabsf(sOscFruits[i].y - h * 0.48f);
			if (d < bestDist) { bestDist = d; best = i; }
		}
		if (best >= 0) {
			const OscVizFruit f = sOscFruits[best];
			sOscFruits[best].on = false;
			const float ang = oscRandf(-0.75f, 0.75f);
			const float cs = cosf(ang), sn = sinf(ang);
			for (auto& s : sOscSlashes) {
				if (s.t <= 0.0f) {
					s.x0 = f.x - cs * 36.0f; s.y0 = f.y - sn * 36.0f;
					s.x1 = f.x + cs * 36.0f; s.y1 = f.y + sn * 36.0f;
					s.t = 0.25f;
					break;
				}
			}
			for (int side = 0; side < 2; side++) {
				for (auto& hf : sOscHalves) {
					if (hf.on) continue;
					hf.on = true;
					hf.kind = f.kind;
					hf.part = side ? m3d::PART_RIGHT : m3d::PART_LEFT;
					hf.sprite = f.kind * 3 + 1 + side;
					hf.x = f.x + (side ? 5.0f : -5.0f);
					hf.y = f.y;
					hf.vx = f.vx + (side ? 54.0f : -54.0f);
					hf.vy = f.vy - 30.0f;
					hf.rot = f.rot;
					hf.vr = side ? 4.0f : -4.0f;
					break;
				}
			}
		}
	}

	for (auto& hf : sOscHalves) {
		if (!hf.on) continue;
		hf.x += hf.vx * dt;
		hf.y += hf.vy * dt;
		hf.vy += grav * dt;
		hf.rot += hf.vr * dt;
		if (hf.y > h + 36.0f && hf.vy > 0.0f) hf.on = false;
	}
	for (auto& s : sOscSlashes) {
		if (s.t > 0.0f) s.t -= dt;
	}
}

static void drawRadioFullOsc(float w, float h) {
	const int cur = audio::currentTrack();
	const char* nowName = (cur >= 0 && cur < kTrackCount) ? kTrackRowNames[cur + 1]
#if PORT_CUSTOM_MUSIC
		: (cur >= kTrackCount && cur < audio::trackCount()) ? custom::name(cur - kTrackCount)
#endif
		: "Auto (Shuffle)";

	gfx::clearPanels();
	gfx::rect(0, 0, w, h, rgba(8, 12, 20, 255));
	// Subtle ~22% opaque tempo-synced fruit-slicing overlay matching the active 3D/2D art style
	if (gSave.artStyle == ART_3D && m3d::ready()) {
		m3d::begin(w, PORT_TWO_SCREENS ? gfx::stereoPerZ() : 0.0f);
		if (gSave.skin > 0) m3d::setSkin(&shopSkinLook(gSave.skin - 1));
		for (const auto& f : sOscFruits) {
			if (!f.on) continue;
			m3d::Pose pose = {f.x, f.y, 0.0f, 0.35f, f.rot, f.rot * 0.4f, 0.95f, 0, 0, 0};
			m3d::draw(m3d::MESH_APPLE + f.kind, m3d::PART_WHOLE, pose);
		}
		for (const auto& hf : sOscHalves) {
			if (!hf.on) continue;
			m3d::Pose pose = {hf.x, hf.y, 0.0f, 0.35f, hf.rot, hf.rot * 0.4f, 0.95f, 0, 0, 0};
			m3d::draw(m3d::MESH_APPLE + hf.kind, (m3d::Part)hf.part, pose);
		}
		m3d::setSkin(nullptr);
		m3d::end();
		gfx::rect(0, 0, w, h, rgba(8, 12, 20, 178));
	} else {
		const u32 fruitTint = rgba(255, 255, 255, 72);
		for (const auto& f : sOscFruits) {
			if (f.on) gfx::sprite(SHEET_FRUIT, f.kind * 3, f.x, f.y, 0.98f, 0.98f, f.rot, fruitTint);
		}
		for (const auto& hf : sOscHalves) {
			if (hf.on) gfx::sprite(SHEET_FRUIT, hf.sprite, hf.x, hf.y, 0.98f, 0.98f, hf.rot, fruitTint);
		}
	}
	for (const auto& s : sOscSlashes) {
		if (s.t > 0.0f) {
			const float a = clampf(s.t / 0.25f, 0.0f, 1.0f);
			appSeg(s.x0, s.y0, s.x1, s.y1, 3.2f * a, rgba(255, 240, 170, (u8)(64 * a)));
		}
	}

	drawOscLive(0, 0, w, h, gSave.oscStyle, true);
	gfx::rect(0, 0, w, 26, rgba(8, 12, 20, 185));
	fitText(nowName, 12, 5, 0.42f, w * 0.60f, COL_ACCENT, ALIGN_LEFT);
	fitText(kOscNames[radioClampOsc(gSave.oscStyle)], w - 12, 6, 0.34f, w * 0.34f, COL_DIM, ALIGN_RIGHT);
	gfx::rect(0, h - 22, w, 22, rgba(8, 12, 20, 180));
	gfx::text("PRESS TAB / SELECT / TAP TO RETURN", w * 0.5f, h - 17, 0.34f, COL_CREAM, ALIGN_CENTER);
}

static void drawRadioTop() {
	if (sRadioOsc) {
		drawRadioFullOsc(400.0f, 240.0f);
		return;
	}
	const int cur = audio::currentTrack();
	const char* nowName = (cur >= 0 && cur < kTrackCount) ? kTrackRowNames[cur + 1]
#if PORT_CUSTOM_MUSIC
		: (cur >= kTrackCount && cur < audio::trackCount()) ? custom::name(cur - kTrackCount)
#endif
		: "Auto (Shuffle)";

	topPanel(24, 16, 352, 208);
	gfx::text("RADIO", 200, 26, 0.56f, COL_ACCENT, ALIGN_CENTER);
	gfx::text("NOW PLAYING:", 200, 52, 0.34f, COL_DIM, ALIGN_CENTER);
	fitText(nowName, 200, 68, 0.44f, 320, COL_CREAM, ALIGN_CENTER);
	drawOscLive(48, 92, 304, 68, gSave.oscStyle, false);
	char buf[96];
	const char* menuStr = gSave.menuTrack == 0 ? "Auto"
		: (gSave.menuTrack <= kTrackCount ? kTrackRowNames[gSave.menuTrack]
#if PORT_CUSTOM_MUSIC
		: ((int)gSave.menuTrack - 1 - kTrackCount < custom::count() ? custom::name((int)gSave.menuTrack - 1 - kTrackCount) : "Custom")
#else
		: "Custom"
#endif
		);
	const char* bossStr = gSave.bossMusic == 0 ? "Off" : (gSave.bossMusic == 1 ? "Auto" : (gSave.bossMusic <= kTrackCount + 1 ? kTrackRowNames[gSave.bossMusic - 1] : "Custom"));
	snprintf(buf, sizeof buf, "MENU/GAME: %s", menuStr);
	fitText(buf, 200, 170, 0.34f, 320, COL_CREAM, ALIGN_CENTER);
	snprintf(buf, sizeof buf, "BOSS: %s", bossStr);
	fitText(buf, 200, 186, 0.34f, 320, COL_DIM, ALIGN_CENTER);
#if PORT_CUSTOM_MUSIC
	if (custom::importOpen())
		fitText("Pick your songs in the window that opened.", 200, 203, 0.31f, 324, COL_ACCENT, ALIGN_CENTER);
	else if (sRadioNoteT > 0.0f)
		fitText(sRadioNote, 200, 203, 0.31f, 324, COL_ACCENT, ALIGN_CENTER);
	else
		gfx::text("TAB / SELECT: OSCILLOSCOPE", 200, 203, 0.32f, COL_ACCENT, ALIGN_CENTER);
#else
	gfx::text("TAB / SELECT: OSCILLOSCOPE", 200, 203, 0.32f, COL_ACCENT, ALIGN_CENTER);
#endif
}

#if PORT_CUSTOM_MUSIC
static void radioImportTick() {
	if (sRadioNoteT > 0.0f) sRadioNoteT -= kDt;
	char first[128];
	const int added = custom::importDone(first, sizeof first);
	if (added == -2) {
		if (!custom::openFolder()) {
			snprintf(sRadioNote, sizeof sRadioNote, "%s", custom::folder());
			sRadioNoteT = 5.0f;
		}
		return;
	}
	if (added < 0) return;
	custom::scan();
	if (added > 0 && first[0]) {
		const size_t folderLen = strlen(custom::folder());
		int pickTrack = -1;
		for (int i = 0; i < custom::count(); i++) {
			if (strcmp(custom::path(i) + folderLen, first) == 0) {
				pickTrack = kTrackCount + i;
				break;
			}
		}
		if (pickTrack >= 0) {
			RadioEntry list[128];
			const int n = radioBuildList(list, 128);
			for (int i = 0; i < n; i++) {
				if (list[i].track == pickTrack) {
					sRadioSel = i;
					radioPreviewEntry(list[i]);
					break;
				}
			}
		}
	}
	if (added == 0) snprintf(sRadioNote, sizeof sRadioNote, "No new songs added.");
	else snprintf(sRadioNote, sizeof sRadioNote, added == 1 ? "Added 1 song." : "Added %d songs.", added);
	sRadioNoteT = 4.0f;
}
#endif

static bool radioHit(const Button& b, int x, int y) {
	return x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h;
}

static void updateRadio(const Input& in, bool wasTouching) {
	u32 scopeKey = KEY_SELECT;
#ifdef KEY_TAB
	scopeKey |= KEY_TAB;
#endif
	if (sRadioOsc) {
		updateRadioOscViz(kDt, PORT_TWO_SCREENS ? 400.0f : kFieldW, PORT_TWO_SCREENS ? 240.0f : kFieldH);
		if ((in.down & (scopeKey | KEY_B)) || (in.touching && !wasTouching)) {
			audio::click();
			sRadioOsc = false;
		}
		return;
	}

	if (sRadioTyping) {
		const int st = port::textPoll(sRadioQuery, sizeof sRadioQuery);
		if (st != 0) sRadioTyping = false;
		sRadioScroll = 0.0f;
	}

#if PORT_CUSTOM_MUSIC
	radioImportTick();
#endif

	RadioEntry list[128];
	const int n = radioBuildList(list, 128);
	if (sRadioSel >= n) sRadioSel = n > 0 ? n - 1 : 0;

	if ((in.down & scopeKey) && !sRadioTyping) {
		audio::click();
		sRadioDropOpen = false;
		sRadioOsc = true;
		return;
	}
	if ((in.down & KEY_X) && !sRadioTyping && sRadioSel >= 0 && sRadioSel < n && !list[sRadioSel].isAuto) {
		audio::click();
		radioToggleFav(list[sRadioSel].track);
		return;
	}
	if ((in.down & KEY_Y) && !sRadioTyping) {
		audio::click();
		sRadioDropOpen = false;
		sRadioTyping = true;
		port::textStart(sRadioQuery, 24, false, "Search tracks...");
		return;
	}
	if (in.down & KEY_B) {
		if (sRadioTyping) {
			port::textStop();
			sRadioTyping = false;
			return;
		}
		if (sRadioDropOpen) {
			sRadioDropOpen = false;
			return;
		}
		audio::click();
		leaveRadio();
		return;
	}

	const float viewH = 168.0f;
	const float rowH = sRadioGrid ? 50.0f : 34.0f;
	const int cols = sRadioGrid ? 2 : 1;
	const int rows = (n + cols - 1) / cols;
	const float maxScroll = clampf(rows * rowH - viewH, 0.0f, 9999.0f);

	if (in.wheel != 0) sRadioScroll = clampf(sRadioScroll - in.wheel * 28.0f, 0.0f, maxScroll);

#if PORT_CUSTOM_MUSIC
	const Button importBtn = {122, 10, 56, 22, "IMPORT"};
	const Button scopeBtn = {182, 10, 56, 22, "SCOPE"};
	const Button dropBtn = {242, 10, 68, 22, ""};
	const float dropX = 242.0f, dropW = 68.0f;
#else
	const Button scopeBtn = {174, 10, 60, 22, "SCOPE"};
	const Button dropBtn = {238, 10, 72, 22, ""};
	const float dropX = 238.0f, dropW = 72.0f;
#endif
	const Button searchBtn = {12, 42, 224, 20, ""};
	const Button favBtn = {240, 42, 40, 20, "FAVS"};
	const Button clearBtn = {284, 42, 26, 20, "X"};

	if (in.touching) {
		sRadioLastX = in.tx;
		sRadioLastY = in.ty;
	}

	if (in.touching && !wasTouching) {
		if (hit(kBack, in.tx, in.ty)) {
			audio::click();
			leaveRadio();
			return;
		}
#if PORT_CUSTOM_MUSIC
		if (radioHit(importBtn, in.tx, in.ty)) {
			audio::click();
			sRadioDropOpen = false;
			if (!custom::importSongs()) {
				if (!custom::openFolder()) {
					snprintf(sRadioNote, sizeof sRadioNote, "%s", custom::folder());
					sRadioNoteT = 5.0f;
				}
			}
			return;
		}
#endif
		if (radioHit(scopeBtn, in.tx, in.ty)) {
			audio::click();
			sRadioDropOpen = false;
			resetRadioOscViz();
			sRadioOsc = true;
			return;
		}
		if (radioHit(dropBtn, in.tx, in.ty)) {
			audio::click();
			sRadioDropOpen = !sRadioDropOpen;
			return;
		}
		if (sRadioDropOpen) {
			const Button optList = {dropX, 34, dropW, 22, "LIST"};
			const Button optGrid = {dropX, 56, dropW, 22, "GRID"};
			if (radioHit(optList, in.tx, in.ty)) {
				audio::click();
				sRadioGrid = false;
				sRadioDropOpen = false;
				sRadioPreviewIdx = -1;
				sRadioScroll = 0.0f;
				return;
			}
			if (radioHit(optGrid, in.tx, in.ty)) {
				audio::click();
				sRadioGrid = true;
				sRadioDropOpen = false;
				sRadioPreviewIdx = -1;
				sRadioScroll = 0.0f;
				return;
			}
			sRadioDropOpen = false;
		}
		if (radioHit(favBtn, in.tx, in.ty)) {
			audio::click();
			sRadioFavsOnly = !sRadioFavsOnly;
			sRadioScroll = 0.0f;
			sRadioSel = 0;
			sRadioPreviewIdx = -1;
			return;
		}
		if (radioHit(clearBtn, in.tx, in.ty)) {
			audio::click();
			sRadioQuery[0] = 0;
			if (sRadioTyping) { port::textStop(); sRadioTyping = false; }
			sRadioScroll = 0.0f;
			sRadioSel = 0;
			sRadioPreviewIdx = -1;
			return;
		}
		if (radioHit(searchBtn, in.tx, in.ty)) {
			audio::click();
			sRadioTyping = true;
			port::textStart(sRadioQuery, 24, false, "Search tracks...");
			return;
		}
		if (in.ty >= 66 && in.ty <= 234) {
			sRadioDrag = true;
			sRadioDragY = in.ty;
			sRadioMoved = false;
		}
	}

	if (sRadioDrag && in.touching) {
		const int dy = in.ty - sRadioDragY;
		if (dy > 4 || dy < -4) sRadioMoved = true;
		if (sRadioMoved) {
			sRadioScroll = clampf(sRadioScroll - dy, 0.0f, maxScroll);
			sRadioDragY = in.ty;
		}
	}

	if (sRadioDrag && !in.touching) {
		sRadioDrag = false;
		if (!sRadioMoved && sRadioLastY >= 66 && sRadioLastY <= 234) {
			const float relY = (sRadioLastY - 66.0f) + sRadioScrollDraw;
			const int r = (int)(relY / rowH);
			const int c = sRadioGrid ? (sRadioLastX >= 160 ? 1 : 0) : 0;
			const int idx = r * cols + c;
			if (idx >= 0 && idx < n) {
				if (idx == sRadioSel && sRadioPreviewIdx == idx) {
					radioEquipEntry(list[idx]);
				} else {
					sRadioSel = idx;
					sRadioPreviewIdx = idx;
					audio::click(0.45f);
					radioPreviewEntry(list[idx]);
				}
			}
		}
	}

	if (!sRadioTyping && n > 0) {
		int next = sRadioSel;
		if (in.down & KEY_UP) next -= cols;
		if (in.down & KEY_DOWN) next += cols;
		if (sRadioGrid && (in.down & KEY_LEFT) && (sRadioSel % cols) > 0) next--;
		if (sRadioGrid && (in.down & KEY_RIGHT) && (sRadioSel % cols) + 1 < cols && sRadioSel + 1 < n) next++;
		if (next < 0) next = 0;
		if (next >= n) next = n - 1;
		if (next != sRadioSel) {
			sRadioSel = next;
			sRadioPreviewIdx = next;
			audio::click(0.45f);
			radioPreviewEntry(list[sRadioSel]);
			const int row = sRadioSel / cols;
			const float topY = row * rowH;
			const float botY = topY + rowH;
			if (topY < sRadioScroll) sRadioScroll = topY;
			if (botY > sRadioScroll + viewH) sRadioScroll = botY - viewH;
		}
		if (in.down & KEY_A) {
			if (sRadioPreviewIdx == sRadioSel) radioEquipEntry(list[sRadioSel]);
			else {
				sRadioPreviewIdx = sRadioSel;
				audio::click(0.45f);
				radioPreviewEntry(list[sRadioSel]);
			}
		}
	}

	sRadioScroll = clampf(sRadioScroll, 0.0f, maxScroll);
	sRadioScrollDraw += (sRadioScroll - sRadioScrollDraw) * 0.28f;
}

static void radioWrapTitle(const char* src, int maxChars, char* line1, int cap1, char* line2, int cap2) {
	line1[0] = 0;
	line2[0] = 0;
	if (!src || !src[0]) return;
	const int len = (int)strlen(src);
	if (len <= maxChars) {
		snprintf(line1, cap1, "%s", src);
		return;
	}
	int split = -1;
	for (int i = maxChars; i >= 1; i--) {
		if (src[i] == ' ' || src[i] == '-' || src[i] == '_') {
			split = i;
			break;
		}
	}
	if (split <= 0) split = maxChars;
	int n1 = split < cap1 - 1 ? split : cap1 - 1;
	memcpy(line1, src, n1);
	line1[n1] = 0;
	const char* rest = src + split;
	while (*rest == ' ') rest++;
	if (*rest) snprintf(line2, cap2, "%s", rest);
}

static void drawRadio() {
	if (sRadioOsc) {
		const int cur = audio::currentTrack();
		const char* nowName = (cur >= 0 && cur < kTrackCount) ? kTrackRowNames[cur + 1]
#if PORT_CUSTOM_MUSIC
			: (cur >= kTrackCount && cur < audio::trackCount()) ? custom::name(cur - kTrackCount)
#endif
			: "Auto (Shuffle)";
		drawPlank(14, 16, 292, 208, false, false);
		gfx::text("OSCILLOSCOPE", 160, 28, 0.50f, COL_ACCENT, ALIGN_CENTER);
		fitText(nowName, 160, 50, 0.38f, 260, COL_CREAM, ALIGN_CENTER);
		drawOscLive(28, 72, 264, 96, gSave.oscStyle, true);
		gfx::text(kOscNames[radioClampOsc(gSave.oscStyle)], 160, 176, 0.36f, COL_ACCENT, ALIGN_CENTER);
		drawPlank(90, 194, 140, 22, true, false);
		gfx::text("EXIT SCOPE", 160, 198, 0.36f, COL_CREAM, ALIGN_CENTER);
		return;
	}

	drawBackArrow(false, false);
#if PORT_CUSTOM_MUSIC
	gfx::text("RADIO", 56, 12, 0.44f, COL_CREAM, ALIGN_LEFT);
	drawPlank(122, 10, 56, 22, false, false);
	gfx::text("IMPORT", 150, 15, 0.30f, COL_ACCENT, ALIGN_CENTER);
	drawPlank(182, 10, 56, 22, false, false);
	gfx::text("SCOPE", 210, 15, 0.30f, COL_CREAM, ALIGN_CENTER);
	drawPlank(242, 10, 68, 22, sRadioDropOpen, false);
	gfx::text(sRadioGrid ? "GRID v" : "LIST v", 276, 15, 0.30f, COL_ACCENT, ALIGN_CENTER);
#else
	gfx::text("RADIO", 58, 11, 0.50f, COL_CREAM, ALIGN_LEFT);
	drawPlank(174, 10, 60, 22, false, false);
	gfx::text("SCOPE", 204, 15, 0.32f, COL_CREAM, ALIGN_CENTER);
	drawPlank(238, 10, 72, 22, sRadioDropOpen, false);
	gfx::text(sRadioGrid ? "GRID v" : "LIST v", 274, 15, 0.32f, COL_ACCENT, ALIGN_CENTER);
#endif

	// Search Bar + FAVS filter toggle (below kBack so zero overlap)
	drawPlank(12, 42, 224, 20, sRadioTyping, false);
	if (sRadioQuery[0]) {
		char qbuf[32];
		snprintf(qbuf, sizeof qbuf, "%s%s", sRadioQuery, sRadioTyping ? "_" : "");
		fitText(qbuf, 22, 46, 0.34f, 204, COL_CREAM, ALIGN_LEFT);
	} else {
		gfx::text(sRadioTyping ? "_" : "Search title or tag...", 22, 46, 0.34f, sRadioTyping ? COL_ACCENT : COL_DIM);
	}
	drawPlank(240, 42, 40, 20, sRadioFavsOnly, false);
	gfx::text("FAVS", 260, 46, 0.28f, sRadioFavsOnly ? COL_ACCENT : COL_CREAM, ALIGN_CENTER);
	drawPlank(284, 42, 26, 20, false, false);
	gfx::text("X", 297, 46, 0.34f, COL_CREAM, ALIGN_CENTER);

	RadioEntry list[128];
	const int n = radioBuildList(list, 128);

	gfx::setClip(10, 66, 300, 168);
	if (n == 0) {
		gfx::text("No matching tracks.", 160, 136, 0.38f, COL_DIM, ALIGN_CENTER);
	} else {
		const float rowH = sRadioGrid ? 50.0f : 34.0f;
		const int cols = sRadioGrid ? 2 : 1;
		for (int i = 0; i < n; i++) {
			const int r = i / cols;
			const int c = i % cols;
			const float x = sRadioGrid ? (14.0f + c * 148.0f) : 14.0f;
			const float y = 66.0f + r * rowH - sRadioScrollDraw;
			const float w = sRadioGrid ? 144.0f : 292.0f;
			const float h = sRadioGrid ? 46.0f : 31.0f;
			if (y + h < 64.0f || y > 236.0f) continue;

			const bool sel = (i == sRadioSel);
			const bool eq = radioIsEquipped(list[i]);
			const bool fav = !list[i].isAuto && radioIsFav(list[i].track);
			drawPlank(x, y, w, h, sel, false);
			if (eq) gfx::rect(x, y, 3, h, COL_ACCENT);
			if (fav) gfx::text("*", x + 6, y + 3, 0.36f, rgba(255, 220, 90, 255));

			const bool isCust = !list[i].isAuto && !list[i].isBoss && list[i].track >= kTrackCount;
			const char* kindLbl = list[i].isAuto ? "AUTO" : (list[i].isBoss ? "BOSS" : (isCust ? "CUST" : "REG"));
			const u32 kindCol = list[i].isAuto ? COL_ACCENT : (list[i].isBoss ? rgba(255, 110, 110, 255) : (isCust ? rgba(140, 245, 190, 255) : rgba(130, 210, 255, 255)));
			const float kBadgeScale = PORT_3DS ? 0.31f : 0.28f;
			char l1[40], l2[40];
			radioWrapTitle(list[i].title, sRadioGrid ? 18 : 20, l1, sizeof l1, l2, sizeof l2);
			const u32 titleCol = sel ? COL_ACCENT : COL_CREAM;
			if (sRadioGrid) {
				if (l2[0]) {
					fitText(l1, x + 10, y + 5, 0.31f, w - 20, titleCol, ALIGN_LEFT);
					fitText(l2, x + 10, y + 17, 0.30f, w - 20, titleCol, ALIGN_LEFT);
					gfx::text(kindLbl, x + 10, y + 32, kBadgeScale, kindCol);
					if (eq) gfx::text("IN USE", x + w - 10, y + 32, kBadgeScale, COL_ACCENT, ALIGN_RIGHT);
				} else {
					fitText(l1, x + 11, y + 8, 0.34f, w - 22, titleCol, ALIGN_LEFT);
					gfx::text(kindLbl, x + 11, y + 28, kBadgeScale, kindCol);
					if (eq) gfx::text("IN USE", x + w - 11, y + 28, kBadgeScale, COL_ACCENT, ALIGN_RIGHT);
				}
			} else {
				if (l2[0]) {
					fitText(l1, x + 12, y + 4, 0.32f, w - 102, titleCol, ALIGN_LEFT);
					fitText(l2, x + 12, y + 16, 0.31f, w - 102, titleCol, ALIGN_LEFT);
				} else {
					fitText(l1, x + 12, y + 9, 0.35f, w - 102, titleCol, ALIGN_LEFT);
				}
				if (eq) gfx::text("IN USE", x + w - 52, y + 10, kBadgeScale, COL_ACCENT, ALIGN_RIGHT);
				gfx::text(kindLbl, x + w - 12, y + 10, kBadgeScale, kindCol, ALIGN_RIGHT);
			}
		}
	}
	gfx::clearClip();

	if (sRadioDropOpen) {
#if PORT_CUSTOM_MUSIC
		const float dx = 242.0f, dw = 68.0f;
#else
		const float dx = 238.0f, dw = 72.0f;
#endif
		drawPlank(dx, 34, dw, 22, !sRadioGrid, false);
		gfx::text("LIST", dx + dw * 0.5f, 39, 0.32f, !sRadioGrid ? COL_ACCENT : COL_CREAM, ALIGN_CENTER);
		drawPlank(dx, 56, dw, 22, sRadioGrid, false);
		gfx::text("GRID", dx + dw * 0.5f, 61, 0.32f, sRadioGrid ? COL_ACCENT : COL_CREAM, ALIGN_CENTER);
	}
}
