# Fruit Slicer: Fully Blended: Design Draft v1.0

**Status: DRAFT ONLY. Nothing is built. Do not start implementation until the user says "go".**

Spin-off of `Fruit Slicer: Orchard Blast`. A narrative murder-mystery visual novel.

## 1. Concept & Twist

Somebody has been slicing the orchard's bosses like it is nothing. You are Detective **Sage Pith** (placeholder name, they/them), a retired ninja/blade-slicer haunted by your own slicing past, with 5 days to solve the case.

- **Victims:** the 7 bosses from *Fruit Slicer: Orchard Blast*.
- **Suspects:** 6 *Fruit Slicer* player archetypes.
- **Meta twist:** The Narrator (present as fourth-wall-breaking caption text from the very first scene) is **NickBin, the developer of Fruit Slicer**, who caused all this pain for everyone by making the game. This inverts *Orchard Blast*'s Room 25 speech ("You aren't just any ninja... you're a cold-blooded murderer").

## 2. Tone, Rating & Writing Style Guide

- **Tone:** Dark-comedy noir. A deadpan, hard-boiled detective taking fruit murders completely seriously, paired with fruit puns and the Room 25 dark undercurrent.
- **Influences:** *Ace Attorney* (witness interviews, press/present, absurd logic), *Her Story* / *Return of the Obra Dinn* (deduction from evidence), and *Orchard Blast*'s Room 25 boss dialogue ("these fruits had lives!").
- **Rating target:** E10+ / PEGI 7. Cartoon violence only (juice, pulp, and puns), with no real gore or human violence.

### Three Distinct Voices

1. **Detective Sage Pith (First-Person Noir + Spoken Lines):**
   - Internal monologue renders in italic-style narration boxes using short, fruit-twisted noir similes ("The rind was thick. The alibi thicker.").
   - Spoken dialogue uses standard speaker boxes.
   - Fixed default name and pronouns (no player naming) keep the prose tight; both live in the editable strings file so you can swap them anytime.
2. **Suspects (6 Player Archetypes):**
   - Each suspect has one distinct verbal tic tied to their playstyle so their lines are recognizable even without looking at the name plate.
3. **The Narrator (NickBin):**
   - Separate caption box style.
   - Starts dry and helpful ("Nobody asked the kiwi. Nobody ever does."), grows increasingly self-aware and defensive across Days 3 to 5, and delivers the meta confession in the true ending.

### Practical Writing Rules

- Fit each dialogue box within ~5 wrapped lines (matching `source/orchard_ui.inc` box metrics).
- Keep one beat per box, and land punchlines on the last word.
- Carry over the dry humor of `source/splash_lines.inc` ("The kiwi saw everything.", "Lemons were warned.") for room-examine quips.
- Zero em dashes (`\u2014`) or double-hyphen dashes (`"--"`) anywhere in scripts or strings (enforced by the translation/script validator).

### Concrete Writing Samples (Draft Script Format)

**1. Opening noir monologue + dry Narrator interjection:**
```
[scene day1_orchard]
bg orchard_gate_night
show melon_victim center

Narrator: Nobody asked the kiwi. Nobody ever does.
Sage: *Rain on the orchard roof. Watermelon juice on the cobblestones. I hung up my blade three years ago, yet here I am, knee-deep in pulp again.*
Narrator: You are the one who clicked "New Case," Detective. Don't blame the weather.
```

**2. Clue zoom-in examination:**
```
[inspect clue_melon_rind]
#zoom evidence_melon_rind
Sage: *Clean 45-degree bevel along the equator. No serrated teeth marks. Whoever swung this knew the exact hitbox.*
#evidence melon_rind
```

**3. Cross-examination contradiction + wrong-evidence penalty:**
```
[cross_exam day2_cheater_1]
Cheater: "I couldn't have been near the Bomb King! I was grinding a 999,999 score in Classic with my eyes closed!"
> Press -> day2_cheater_press_1
> Present Evidence -> #check_present

[on_present tag_receipt]
Sage: "Your six-character tag updated at 2:14 AM, right when the fuse blew. You weren't in Classic. You were editing the save."
Cheater: "H-hey! That's a client-side desync!"

[on_wrong]
#set trust_cheater -1
Narrator: Truly inspiring detective work, Sage. Next, try accusing the pineapple of tax fraud.
Sage: *His trust meter dropped. Mine wasn't doing much better.*
```

## 3. Case Structure, Day Loop & Endings

- **Scope:** Short (~2 to 3 hours), one big case, **5 days**, **4 endings**.
- **Daily hub:** **3 locations available per day** (rotating as the story unlocks them, across **8 to 10 unique backgrounds** total) and **4 actions per day**.
  - Visiting a location or interviewing a suspect costs 1 action.
  - Examining clues inside a visited room is free.
  - When actions hit 0 (or when the player chooses to end the day early), the night event plays and the next boss falls.
- **Trust & wrong presentations:** Forgiving with a visible cost. Presenting wrong evidence lowers that suspect's trust (shown as a small juice-meter bar in their Notebook profile) and triggers the Narrator mocking Sage, with no game over. The 4-action day clock is the real pressure.

### Day-by-Day Outline

| Day | Opens With | Night Victim | Focus |
| --- | --- | --- | --- |
| 1 | The Big Melon already sliced at the Orchard Gate | The Bomb King | Learn exploration, clue zoom, and Notebook; meet all 6 suspects |
| 2 | Bomb King's blast crater | The Pineapple Guard | First alibis and first cross-examinations |
| 3 | The Inferno Kitchen | The Inferno Pepper | Contradictions pile up, Narrator slips, red herring peaks |
| 4 | The Milestone Manor | Dusty Durian, then Lord Lemon | Trust paths split; clues point outside the suspect pool |
| 5 | The final day | Aggro Apple (survives or falls based on trust and clues) | Final accusation and ending |

### Planned Locations (9 Backgrounds)

1. **Detective Office:** Sage's coat rack with retired blade and the case board.
2. **Orchard Gate at Night:** Day 1 crime scene (The Big Melon).
3. **Crater Clearing:** Day 2 crime scene (The Bomb King).
4. **Guardhouse & Trophy Shelf:** Pineapple Guard / Leaderboard & Achievements hub.
5. **Inferno Kitchen:** Day 3 crime scene (The Inferno Pepper / Recipe props).
6. **Zen Garden & Radio Booth:** Zen-Mode Monk & Beat Slice / Radio hangout.
7. **Workshop & Mod Shed:** The Modder's workspace and `.zip` crates.
8. **Milestone Manor Hall:** Day 4 crime scene (Dusty Durian & Lord Lemon).
9. **The Dev Console / Accusation Room:** Day 5 climax and meta reveal.

### The 4 Endings

1. **True Ending ("Fully Blended"):** Accuse NickBin using accumulated meta contradictions; triggers the developer confession.
2. **Wrong Accusation:** Pin the murders on a player archetype; the Narrator gloats.
3. **Detective Did It:** Sage's past slicer self takes the blame (echoing the Room 25 twist).
4. **Case Unsolved:** Run out of days without the key deduction; the orchard gets sliced anyway.

## 4. Cast & Asset Budget

- **14 characters total:** Sage, 6 suspects, 7 boss victims (plus the Narrator as caption text with no regular sprite, and an optional reveal/confession card at the finale).
- **Expressions:** **3 expressions per active speaker** (neutral, talking/reacting, shocked or sly). Bosses only need a victim pose as a story prop. All drawn in the original sticker style and generated by Python scripts.

### Detective
- **Sage Pith** (they/them, placeholder name/pronouns in editable strings): world-weary ex-ninja in a bamboo-green trench coat, with an old blade stuck in the office coat rack.

### Victims (7 Orchard Blast Bosses)
The Big Melon, The Bomb King, The Pineapple Guard, The Inferno Pepper, Dusty Durian, Lord Lemon, and Aggro Apple. Each leaves a short "last words" or crime-scene log entry in the Notebook.

### Suspects (6 Fruit Slicer Player Archetypes)
Drawn as stylized ninja avatars in the original sticker art. Each alibi anchors on a real *Fruit Slicer* mode or feature:

| Suspect | Alibi Anchors On | Verbal Tic |
| --- | --- | --- |
| The Leaderboard Cheater | Online leaderboards, 6-char tags | Speaks in ranks, brackets, and "totally legit" disclaimers |
| The Zen-Mode Monk | Zen mode, the Radio | Calm, overly literal, quotes track moods |
| The Speedrunner | Boss Rush, Beat Slice | Counts frames, splits, and tenths of a second |
| The Achievement Hunter | Achievements, Shop | Treats conversations like checklist boxes |
| The Casual Mobile Player | Android touch, one-handed play | Distracted, blames thumb slips and bus rides |
| The Modder | Mods menu, `.zip` packs | Talks about file paths, overrides, and "just a small tweak" |

## 5. Room Exploration, Evidence Zoom & Input

- **Pure visual novel:** No slicing minigames; no blade or fruit-physics code carried over from *Orchard Blast*.
- **Interactive rooms:** Highlight characters to speak with them, or highlight clues to inspect them.
- **Evidence Zoom flow:** Selecting a clue smoothly zooms its sprite to the center of the screen (top screen on 3DS), dims the room slightly, displays a dialogue box with its description, and files it into the Notebook's Evidence tab.
- **Cross-examination:** Cycle witness statements, Press for extra detail, or Present an item from Evidence.

### Input Matrix

- **Windows / Linux / Web:** Mouse hover/click, Arrow keys or WASD + Enter/Space, Gamepad D-pad/stick + A/B, Escape for Pause/Back.
- **Android / Touch:** Direct tap on hotspots, choices, and utility bar.
- **Nintendo 3DS:** Circle Pad / D-Pad snap-selects between hotspots in the room (no free cursor) and `A` selects. The bottom screen renders a miniature 320x240 scene map of the current room so players can also tap hotspots and characters directly.

## 6. Visual Identity ("Orchard Noir") & Procedural Art

- **Orchard Noir:** Keeps the sticker/vector art and plank heritage of *Fruit Slicer*, shifted to a nighttime noir direction so it reads immediately as a spin-off.
- **Purpose-driven palette (WCAG AA checked):** Deep midnight navy/plum base, warm cream case-paper/text, crimson juice accent, and muted amber desk-lamp highlight, plus full High Contrast mode support.
- **Menus:** Styled as a detective's desk and cork/case board (manila case folders, pinned evidence tags, juice-stained notebook, red string accents) instead of *Orchard Blast*'s wooden signs.
- **Vector Logo:** `FRUIT SLICER: FULLY BLENDED` with a blender motif, drawn as procedural vector geometry like `port/vector_logo.cpp`.
- **Dialogue Box:** Lifted from the Room 25 plank box in `source/orchard_ui.inc`, restyled with a case-file speaker name plate and crimson accent trim.
- **100% Python-generated art:** Scripts modeled on `tools/gen_assets.py` generate character poses/expressions, victim props, 8 to 10 backgrounds, evidence icons, case-board UI, and achievement icons. No hand-drawn source PNGs.

## 7. Audio

- **Soundtrack:** New noir-jazz / lo-fi tracks generated procedurally in the style of `tools/gen_audio.py`, weaving in a few remixed motifs from *Fruit Slicer*'s menu theme (no copied tracks).
- **SFX:** Per-speaker text blips (extending `SFX_BOSS_BLIP` with character-specific pitch/timbre), clue-zoom sting, contradiction/objection sting, trust-drop sound, and final reveal sting.

## 8. Menus, Notebook & Features

- **Title Screen:** New Case, Continue, Case Files (chapter and ending select), Extras, Options, Credits, Quit.
- **Saves:** 3 manual save slots + 1 autosave slot (versioned binary layout with FNV-1a checksum modeled on `source/save.cpp`).
- **In-Game Utility Bar:** Notebook, Log (scrollable backlog), Auto, Skip, Menu/Pause.
- **Notebook:** Three tabs:
  - **Evidence:** Collected clues with re-zoom inspection.
  - **Suspect Profiles:** Bio, known alibis, and visible juice-meter trust bar.
  - **Timeline:** Day-by-day murder log.
- **Options:** Language picker (displaying native names), text speed, auto-advance speed, skip read-only toggle, master/music/SFX volumes, Calm FX, High Contrast, Large Text, text size, script folder / Web script import, controls view.
- **Extras:** Endings Gallery (4 slots), Character Gallery, Music Room, Achievements (~20 achievements covering all 4 endings, interviewing every suspect, collecting all clues, catching contradictions without trust loss, and joke achievements).
- **Credits:** Scrolling reel.
- **Pause Menu:** Resume, Save, Load, Notebook, Options, Return to Title.

## 9. Orchard Blast Relationship (One-Way Only)

- **Orchard Blast stays completely untouched.** Nothing is added to or changed in the *Orchard Blast* repositories.
- **Optional one-way save read:** If *Fully Blended* detects an existing *Orchard Blast* `save.bin` (same parent save directory on Windows/Linux, or shared storage on Android), a few lines in Sage's "case file on you" personalize using your best Room, most-sliced fruit, and 6-character Ninja tag. Without a save, it falls back cleanly to default lines. Web and 3DS skip cross-app save detection.

## 10. Editable Scripts & RustCleanup-Style Multi-Language System

### Human-Editable Story Scripts (`script/*.txt`)
Plain-text markup loaded from `romfs`, overridable without rebuilding:
- **Windows / Linux / Android:** `script/` folder beside the executable/storage.
- **Nintendo 3DS:** `sd:/fully-blended/script/`.
- **Web:** Import button saving custom script/language packs to IndexedDB (mirroring the Mods `.zip` import pattern).
- **Core directives:** `[scene id]`, `bg <id>`, `show <char> <expr> [slot]`, `hotspot <id> <rect> <target>`, `clue <id> <icon> <label>`, `Speaker: text`, `> choice text -> label`, `#set <var> <delta>`, `#if <cond> -> label`, `#evidence <id>`, `#present <id> -> label`, `#wrong -> label`.

### Multi-Language System (Modeled on `RustCleanup/src/i18n.rs` + `lang/*.txt`)
- **Format:** English text is the lookup key. Language files hold pairs of lines (English line followed by its translation, separated by blank lines; `#` lines are comments).
- **Placeholders:** Positional `{0}`, `{1}`, ... via `trf()` so translations can reorder inserted values (day numbers, trust counts, or optional *Orchard Blast* stats).
- **Split files per language:** `lang/<code>_ui.txt` (menus, options, notebook headers, credits, achievements) and `lang/<code>_story.txt` (dialogue, choices, evidence descriptions) using the exact same line-pair format.
- **12 supported languages (matching RustCleanup):** `en` (English), `es` (Español), `pt` (Português), `fr` (Français), `de` (Deutsch), `it` (Italiano), `nl` (Nederlands), `pl` (Polski), `tr` (Türkçe), `ru` (Русский), `ja` (日本語), `zh` (简体中文). Options shows native names and auto-detects OS/system locale on first launch with English fallback.
- **Automated parity check (`every_string_is_translated`):** Scans all `tr()`/`trf()`/`n_()` UI keys and all `script/*.txt` lines, failing if any shipped language file is missing a string, has mismatched `{0}`/`{1}` placeholders, or contains an em dash (`\u2014`).

### Font & Unicode Upgrade (Required Beyond Orchard Blast)
*Orchard Blast*'s current `source/font_metrics.h` / `tools/gen_assets.py` only bakes 51 uppercase ASCII stroke glyphs (`FONT_FILL 51`, `kFontIndex[96]`), which cannot render lowercase letters, accented Latin (`á é í ó ú ñ ¿ ¡`), Cyrillic, or Japanese/Chinese.

*Fully Blended* upgrades the font pipeline:
- **UTF-8 decoding + per-language glyph atlases:** `tools/gen_fonts.py` scans `script/*.txt` and `lang/<code>_*.txt` to collect every unique UTF-8 codepoint used per language and bakes compact per-language glyph atlases. Atlases load on demand when switching languages so 3DS linear RAM stays within budget even for `ja` and `zh`.
- **Custom script fallback:** On desktop/Web/Android, if a user imports an override script with characters outside the baked set, an on-demand fallback glyph path renders them without missing-glyph boxes.
- **UTF-8 layout & wrapping:** Extend `orcLayoutLines` (`source/orchard_ui.inc`) into `dlgLayoutLines` supporting both space-delimited wrapping (Latin/Cyrillic) and character-boundary wrapping with kinsoku punctuation rules (Japanese/Chinese), plus localized punctuation pauses (`。`, `！`, `？`, `、`) in the typewriter loop.

## 11. Engine, Dual-Repo Architecture & Platform Targets

- **Engine reuse:** Copies *Fruit Slicer*'s `port/` layer (SDL2, DirectX/OpenGL/Vulkan/Software renderers, audio mixer, binary save, Emscripten WebGL2 + IndexedDB, Android Gradle/JNI, 3DS libctru/citro2d).
- **Reusable dialogue module:** Lifts the hardcoded Room 25 cutscene in `source/orchard_ui.inc` (`room50CutsceneBox`, `orcLayoutLines`, `room50CharAnim`, `updateRoom50Cutscene`, `SFX_BOSS_BLIP`, Calm FX, High Contrast outline pass, Large Text) into `source/dialogue.h` / `source/dialogue.cpp` driven by the script loader.
- **Two new repos (mirroring Fruit Slicer):**
  - `fruit-slicer-fully-blended` (Windows, Linux, Android, Web)
  - `fruit-slicer-fully-blended-3ds` (Nintendo 3DS `.cia` and `.3dsx`)
  - Byte-identical VN core listed in `shared-files.txt` and synced via `scripts/sync-shared.py`.
- **3DS dual-screen layout:**
  - **Top screen (400x240):** Backgrounds, character sprites, evidence pop-ins, and zoomed clues.
  - **Bottom screen (320x240):** Dialogue box (typewriter + speaker name plate), tappable choice buttons, utility bar (Notebook, Log, Auto, Skip, Menu); switches to the interactive 320x240 miniature scene map during room exploration.
- **Single-screen builds (Windows, Linux, Android, Web):** Dynamic aspect ratio fills the window or phone; dialogue box docks across the bottom of the scene with the same utility bar and choice buttons above it.

## 12. Release Plan, Lab Verification & Project Rules

- **v1.0.0 release:** Free itch.io release (Web playable + Windows, Linux, Android downloads) and 3DS `.cia`/`.3dsx` on GitHub.
- **User-first publish rule:** You playtest first and push/publish to GitHub and itch.io yourself; AI never pushes or publishes. Delete all test saves before every release.
- **Lab build (`source/lab.inc`):** Every feature ships with real `labCheck` assertions:
  - Script integrity: all scene labels, backgrounds, sprites, and evidence IDs resolve; no dead choices.
  - `every_string_is_translated` parity check across all shipped languages (missing keys, placeholder mismatches, zero em dashes).
  - Dialogue wrap and box-overflow check across all shipped languages (including `ja`, `zh`, `de`, `ru`) on both single-screen and 3DS 320x240 bottom screen.
  - Room exploration hotspot bounds and 3DS miniature map hit-test check.
  - 3-slot + autosave round-trip and optional *Orchard Blast* save-link fallback check.
  - Trust meter, evidence zoom, and all 4 ending reachability checks.
- **Hardware & UX guardrails:** Stay under 400 to 500 MB RAM on your laptop and within 3DS linear RAM caps; run only one test app/emulator at a time; keep popup minimalism (no redundant status banners).

## 13. Small Details to Confirm When Ready to Say "Go"

1. Confirm final repo names (`fruit-slicer-fully-blended` and `fruit-slicer-fully-blended-3ds`).
2. Confirm whether to keep placeholder detective name **Sage Pith** (they/them) or swap before scripting starts.
3. Confirm whether v1.0.0 ships all 12 RustCleanup languages immediately or starts with `en`/`es`/`ja` and rolls out the remaining 9 right after.
