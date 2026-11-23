# Handoff — upstream contribution series (2026-11-15)

Written for the next agent. It assumes no memory of the sessions that produced this work.
Read this file first, then the plan document (path below), then the branches.

---

## 0. TL;DR

A fifteen-phase, stacked, squashed upstream-contribution series for
`p-yukusai/AnimeEffects` is prepared, built and tested, and pushed to the owner's fork
`GbotHQ/AnimeEffects`. **PR #36 is open upstream:**
https://github.com/p-yukusai/AnimeEffects/pull/36 (one PR, 15 commits, opened
2026-11-16).

| item | value |
|---|---|
| series tip | `contrib/2026-11-p15` = `a7653a68` |
| base | current `upstream/master` = `abb4b880` |
| pull request | `p-yukusai/AnimeEffects#36` (open, not draft) |
| phases | 15 stacked branches, one squashed commit each |
| build/test | every phase builds; phases 3-15 pass their suites (counts below) |
| plan | `docs/archive/2026-11-15/CONTRIBUTION-PLAN.md` on `archive/docs-2026-11-15` (fork, tip `526be681`) |
| archive | 38 refs under `archive/2026-11-15/*` + docs branch + a 62 MB bundle |
| working tree | main checkout clean except `notes.md` and this handoff file; reconcile worktree on p15 |

The decisions the owner settled on 2026-11-15 are implemented in phases 13-15:
UI scale + recents (13), multi-key custom-easing paste (14), real CJK support (15).
The exporter is deliberately included. See §6.

---

## 1. MACHINE SAFETY — READ BEFORE BUILDING

The host froze twice during this work. The cause was a mistake in this branch:
the 32 MB Noto Sans CJK collection was put into the **shared** `assets/assets.qrc`.
That qrc is compiled into every test target; Qt's resource compiler expanded the font
into a **162 MB C++ file per target**. The build generated **164 such files, 3.49 GB**;
`build/tests` grew from ~2 GB to **5.0 GB**. It was then built with `-j20` on a disk
already 98% full (5.8 GB free). Both freezes line up exactly with those two builds.
The journal for both boots ends abruptly with no OOM, no "no space" and no GPU reset
message, i.e. a hard freeze whose final logs were never flushed; the exact kernel
mechanism cannot be proven after the reboot, but the measured workload is the only
thing that changed by orders of magnitude.

**The fix, already in phase 15:** the collection is in its own
`assets/fonts/NotoSansCJK.qrc`, added **only to the `AnimeEffects` target**. That
produces one ~159 MB generated file, not 164. The 164 stale files were deleted.
The build tree is back to ~2.6 GB. The disk had ~11 GB free at handoff time; the
2026-11-16 cache/duplicate cleanup brought it to ~34 GB (see §2 and §5).

**Rules that must hold for any further build:**

```bash
df -h /home            # require >= 10 GB free; stop below that
nproc                  # 20 here; do NOT use it as the job count
nice -n 10 cmake --build build --config Debug -j4   # -j4 max, never -j$(nproc)
```

- **No large binary in `assets/assets.qrc`.** Tests embed it. A file is "large" here
  at a few MB; the CJK collection is ~32 MB. If another binary asset is added, put it
  in an app-only `.qrc` and add that qrc only to the application target.
- **Build the application target first**, at `-j2`, and only then the tests:
  `cmake --build build --config Debug --target AnimeEffects -j2`.
- **One build at a time.** Two concurrent `cmake --build` runs corrupt Ninja
  Multi-Config state (see AGENTS.md).
- **Do not run a full suite while another build runs.** Suites are sequential and
  mostly cheap, but the GL/pixel gates take seconds each.
- **Never run `-j20` builds** "because the machine is idle"; the last two freezes
  happened that way.
- The main checkout's `build/` was compiled from the phase-15 tree, its sources were
  reverted (so the binary did not match the sources), and the tree was removed on
  2026-11-16 to free space. Use the reconcile worktree (§2) for a matching build;
  rebuild the main checkout only if its own tree is what you need.

The optional guard discussed with the owner (not implemented): a CMake check that
fails configuration when `assets/assets.qrc` lists a file above a size threshold, or a
CI size check. It would have caught this.

---

## 2. Workspace topology

```
/home/gambot/dev/AnimeEffects                       main checkout
    branch feat/recovered-2026-10-28 @ 324ce343     (the source line, clean except notes.md)
    build/                                          removed 2026-11-16 (was stale; rebuild if needed)

/home/gambot/dev/AnimeEffects-wt/reconcile           the contribution worktree
    branch contrib/2026-11-p15 @ a7653a68            build matches this tree (Debug, Qt 6.12)
    build/                                          ~2.6 GB

/home/gambot/dev/AnimeEffects-wt/bugfix              Blend If work; 52 dirty files; DO NOT TOUCH
/home/gambot/dev/AnimeEffects-audio                  audio UI work; 10 dirty files; DO NOT TOUCH
```

Remotes:

```
origin    git@github.com:GbotHQ/AnimeEffects.git      (owner's fork; push here)
upstream  git@github.com:p-yukusai/AnimeEffects.git   (read only; DO NOT PUSH)
```

Qt is `/home/gambot/Qt/6.12.0/gcc_64`; FFmpeg GPL libavcodec is
`/usr/lib64/ffmpeg/libavcodec.so.62`. The build is Ninja Multi-Config; one
configuration at a time.

`notes.md` in the main checkout is the owner's working notes and is the only modified
tracked file there. Do not commit or delete it. This handoff is an untracked file at
the repository root; move or delete it when it has served its purpose.

---

## 3. What exists in the fork

### 3.1 The fifteen phases

Branch N is one squashed commit whose parent is branch N-1. Phase 1's parent is
`upstream/master`. So PR N must be based on branch N-1, not on master.

| # | branch | content | tip source | suite |
|---|---|---|---|---|
| 1 | `contrib/2026-11-p1` | frame ranges, ruler/playback window, property easing, QML pilot | `f7a1e628` | build only (no suite runner yet) |
| 2 | `contrib/2026-11-p2` | embedded assets, in-process libav encoder, one export path | `5263f585` | build only |
| 3 | `contrib/2026-11-p3` | export destinations, dialog rework, warning policy | `c9ec3c30` | 15/15 |
| 4 | `contrib/2026-11-p4` | DWM popups, Windows deploy | `ab92e172` | 15/15 |
| 5 | `contrib/2026-11-p5` | Qt Quick export dialog and destination picker | `ab4ca9ce` | 21/21 |
| 6 | `contrib/2026-11-p6` | `cmnd::Gesture` | `0dfbb09a` | 23/23 |
| 7 | `contrib/2026-11-p7` | ImGui graph panel | `d0427efe` | 44/44 |
| 8 | `contrib/2026-11-p8` | docked Canvas Painter hosts, Auto easing, Qt 6.12 | `57f5ec23` | 54/54 |
| 9 | `contrib/2026-11-p9` | QML inspector, filters, masks, tree thumbnails | `3cb05a2c` | 67/67 |
| 10 | `contrib/2026-11-p10` | footprint sampling, render probe, residency plan | `08076129` | 75/75 |
| 11 | `contrib/2026-11-p11` | paged layer textures, residency stages | `36a6535f` | 75/75 |
| 12 | `contrib/2026-11-p12` | skeletal weights, base values, docking, mesh content | `324ce343` | 93/93 |
| 13 | `contrib/2026-11-p13` | live recents + MRU fix, UI scale | new work | 95/95 |
| 14 | `contrib/2026-11-p14` | validated, selection-wide custom-easing paste | new work | 96/96 |
| 15 | `contrib/2026-11-p15` | shipped Noto Sans CJK, locale font policy, interface-font setting | new work | 97/97 |

Exact commit ids:

```
p1 6f6bb478   p2 08c2ab57   p3 54fb5490   p4 77227e70   p5 f3d2e63a
p6 caabe784   p7 c9723e63   p8 f7526da9   p9 edb92993   p10 fcfdd1c5
p11 0cd55076  p12 bab260ac  p13 16e38b3d  p14 812b8bf8  p15 a7653a68
```

All 15 branches match `origin` (`git ls-remote` checked). Phases 1-12 are squashed
historical phases; 13-15 are new work written for the 2026-11-15 decisions.

Construction rule that mattered: each phase's line-owned tree is **exactly** the
historical tip's tree for everything the line touched, with master-only files kept.
Paths the line later deleted do not reappear. Four historical defects were repaired in
the phase that hit them:

- phase 1: missing `#include <QSettings>` in `tool_ViewPanel.cpp`;
- phase 9: `tests/asset_remove_layers` did not compile `ThumbnailCache.cpp`;
- phase 8: backported `08c79a23` (marquee half-pixel inset belongs to the rasteriser)
  and its two stale expectations;
- phases 10/11: the mask gate calls `announcePendingPaint()` per the per-paint
  contract, and the tree gate re-addresses its delegate and performs a real
  press + double-click.

`notes.md` and `AGENTS.md` were deliberately removed from every phase.

### 3.2 The reconciled reference branch

`contrib/2026-11-reconciled` (`bb57ade3`) is the full line merged with current master,
with the full merge history. It builds (714 targets) and passes 93/93. It is a
**reference**, not the submission: it still has master's font files and does not have
phases 13-15. Do not send it.

### 3.3 Archive (fork-only, never upstream)

- `archive/2026-11-15/branches/*` — every old branch tip (23).
- `archive/2026-11-15/worktrees/*` — snapshot commits of the 14 dirty worktrees,
  including the Blend If worktree (`blend-if`) and every Windows variant tree.
- `archive/docs-2026-11-15` (tip `526be681`) — `docs/archive/2026-11-15/`:
  SCRATCHPAD, notes, `upstream-review/`, reports, split TSVs, the nine fix patches,
  `REFS.md`, and `CONTRIBUTION-PLAN.md`.
- `.git/backups/animeeffects-full-2026-11-15.bundle` (62 MB, `git bundle verify`
  says complete). Local only; consider copying it off the machine.
- All 14 tags were pushed.

Read the plan without checking out the branch:

```bash
git -C /home/gambot/dev/AnimeEffects show \
  origin/archive/docs-2026-11-15:docs/archive/2026-11-15/CONTRIBUTION-PLAN.md
```

The Blend If work (`fix/bugfix`, 52 dirty files) is preserved but deliberately not
merged: the owner said its scope is undecided and it is not in a mergeable state.

---

## 4. The decisions that are implemented (owner, 2026-11-15)

1. **UI scaling / custom font / recents — adapt the line's own settings.**
   - Phase 13: `generalsettings/ui/uiScale` (75-200%, default 100) is read before
     `QApplication` and applied as `QT_SCALE_FACTOR`, so QML literals, QSS sizes,
     SVG icons and hit areas scale together. It needs a restart (Qt fixes the DPR at
     construction).
   - Phase 13 also fixes the recents MRU bug and makes the menu live: new path first,
     duplicates collapsed, cap 8, removal of unavailable paths, refresh after open,
     after loader removal, and after the settings reset.
   - The interface-font picker is phase 15 (it shares the font stack).
2. **Multi-key bezier paste — done in phase 14.**
   - `util::bezier_text` validates the clipboard form: four finite fields, x1/x2 in
     [0,1], y free to overshoot. ("nan"/"inf" convert with `toDouble` and x outside
     the domain makes the curve non-monotonic; both used to reach the solver.)
   - The picker's Copy/Paste uses it; invalid text explains the format.
   - The key menu (one builder for the timeline and the graph) gains ONE easing
     action, `Paste custom easing`, because a clipboard paste is not a second route
     to the picker's type shortcuts. It applies to every selected component through
     `assignSelectionEasing` — one undo step — and sets both handle modes Free.
3. **Exporter — kept.** Phases 2, 3 and 5 carry it; the series represents the whole
   line. The archived September review's six open exporter findings are **not fixed**;
   they go upstream as-is unless someone fixes them first.
4. **Real CJK support — done in phase 15.**
   - Ships `NotoSansCJK-VF.ttc` (32,682,580 bytes, OFL) with JP/KR/SC/TC/HK families.
   - It **must** stay out of `assets/assets.qrc` (see §1); it is in
     `assets/fonts/NotoSansCJK.qrc`, app-only.
   - Registration includes `.ttf/.ttc/.otf` from `:/fonts`.
   - `LocaleDecider` picks JP for ja, KR for ko, SC for zh, Geist otherwise; a Latin
     UI carries the JP face as fallback, so CJK names render without a system font.
   - `LocaleParam` carries the fallback list; the process font, QML `uiFont` and the
     settings choice use it. The QSS omits `font-family` when a fallback list exists
     (a QSS family would drop the fallback for every widget).
   - The settings gain `Interface font (needs restart)`, seeded from the registered
     families; empty means the locale default.
   - ImGui's loader already adds fallbacks through `QRawFont` and compares its skip
     rule against the Geist bytes that really are source 0, so the shipped face
     arrives there unchanged.
   - `tests/cjk_fonts` pins families, Han/Hangul/kana coverage, painting and the pure
     policy.
5. **Grouping — fifteen stacked phases**, as above. Sending order/split is the only
   grouping decision left.

**Known limitation, disclosed to the owner:** the interface-font setting applies to
the Qt/QML surfaces. ImGui (timeline/graph text) still uses Geist as its primary face
with the CJK fallback; making an arbitrary system font ImGui's primary is a separate
loader change and was not done.

---

## 5. Verification

Current worktree for anything that must match a branch:

```bash
cd /home/gambot/dev/AnimeEffects-wt/reconcile
git checkout contrib/2026-11-p15
df -h /home                                   # >= 10 GB; ~34 GB free after 2026-11-16 cleanup
nice -n 10 cmake --build build --config Debug --target AnimeEffects -j2
nice -n 10 cmake --build build --config Debug -j4
./scripts/run_suites.sh Debug                 # 97/97 expected
```

Single gates after the interface work:

```bash
QT_QPA_PLATFORM=offscreen ./build/tests/Debug/cjk_fonts            # 34 checks
./build/tests/Debug/bezier_text                                    # 20 checks
./build/tests/Debug/recent_files                                   # 16 checks
./build/tests/Debug/ui_scale                                       # 13 checks
QT_QPA_PLATFORM=offscreen ./build/tests/Debug/general_setting_form # settings model
```

Per-phase suites: p3-p15 are green with the counts in §3.1. Phases 1-2 predate
`scripts/run_suites.sh`; their gate is the Debug build. **The logs for the pre-reboot
runs are gone** (`/tmp` was cleared). Post-reboot logs are
`/tmp/p14-*.log`, `/tmp/p15-*.log`, `/tmp/main-suites15.log`.

The app binary in the **reconcile** worktree is 133 MB Debug and contains
`qInitResources_NotoSansCJK`; the CJK families are visible in its strings.

**The ja/ko/zh visual check is done (2026-11-16).** The p15 Debug binary was driven
under `scripts/gui/gpu_headless.sh` (cage, radeonsi, 1280x720) with `QSettings`
seeded to each language and a fresh `XDG_CONFIG_HOME`/`XDG_CACHE_HOME`. The
discriminating part is the font source: this host has `NotoSansCJK-VF.ttc`
installed system-wide (`fc-list` shows 40 faces), so a plain screenshot proves
nothing. All three runs therefore set `FONTCONFIG_FILE` to an empty config
(`fc-list` reports 0 fonts), leaving only application-registered faces
reachable. All three UIs rendered their translated menus and panels with no tofu:
ja `ファイル 編集 パネル 環境設定 ヘルプ 寄付する`, `ツール`, `アニメーション`;
ko `파일 편집 패널 환경 설정 도움말 후원`, `도구`, `애니메이션`; zh
`文件 编辑 面板 偏好设置 帮助 捐赠`, `工具`, `动画`. The three app logs contain
no font/QML warnings (only the expected headless PipeWire/PulseAudio failures).
Screenshots are `/tmp/cjk-{ja,ko,zh}-nofc.png`; the probe scripts are
`/tmp/cjk_shot.sh` and `/tmp/empty-fonts.conf`. They are throwaway: re-create
them as described if needed.
"Children" and "Undo, redo and warnings appear here." stay English in all three
UIs; both are pre-existing `type="unfinished"` entries (the 248-entry debt), not
a phase-15 regression.

---

## 6. Sending (PR open)

**PR #36 is open:** https://github.com/p-yukusai/AnimeEffects/pull/36 — one PR,
`GbotHQ:contrib/2026-11-p15` → `p-yukusai:master`, 15 commits, 1,040 files
(+254,474/−38,118), base `abb4b880`. Opened 2026-11-16 after the final suite passed
97/97. Not a draft; `gh pr checks` reports no checks on the branch.

**Delivery constraint, measured 2026-11-16.** The 15-PR plan as written cannot be
opened on GitHub: a PR's base must be a branch in the TARGET repository, upstream has
no `contrib/*` branches (`git ls-remote upstream 'refs/heads/contrib/*'` = 0), and
`GbotHQ` has `push: false` on `p-yukusai/AnimeEffects` (so the phase branches cannot
be created there). p15 is exactly 15 commits on current `master` (`abb4b880`), so the
practical shapes are:

1. **One PR**, `GbotHQ:contrib/2026-11-p15` → `p-yukusai:master`: 15 commits, the
   cover letter maps phases to commits. Opens today; commit-by-commit review. This is
   the recommendation.
2. **Sequential PRs**: p1 → master, wait for the merge, then p2 → master, and so on.
   A SQUASH merge leaves the next branch's parent outside master, so after each merge
   either the next phase is rebased onto master or the maintainer merges without
   squashing. Fifteen merge cycles.
3. Ask the maintainer for upstream base branches or push access (unlikely).

**The chosen shape is 1.** The cover letter maps the 15 commits and calls out the
four decisions, the Linux-only testing and the known limitations. What was not
included remains excluded: any `archive/*` ref, `archive/docs-2026-11-15`, `notes.md`,
`AGENTS.md`, `SCRATCHPAD.md`, `upstream-review/`, the Blend If snapshot, the local
bundle. Upstream CI (Windows/macOS) has not run on the PR.

---

## 7. What remains / suggested next steps

1. **Read the plan** (§3.3). It is the source of truth for the decisions and the
   phase table.
2. **Review the new phases' diffs** (they are small relative to the series):
   ```bash
   git -C /home/gambot/dev/AnimeEffects-wt/reconcile diff contrib/2026-11-p12 contrib/2026-11-p13 --stat
   git -C /home/gambot/dev/AnimeEffects-wt/reconcile diff contrib/2026-11-p13 contrib/2026-11-p14 --stat
   git -C /home/gambot/dev/AnimeEffects-wt/reconcile diff contrib/2026-11-p14 contrib/2026-11-p15 --stat
   ```
3. ~~**Visually verify CJK** on a ja/ko/zh UI.~~ **Done 2026-11-16**; see §5 for the
   empty-fontconfig method and the result. Do not repeat it without a new font
   change to verify.
4. **Optional improvements:**
   - add the CMake/CI guard against large files in `assets/assets.qrc`. Measured
     2026-11-16 so the threshold is not guessed: the qrc has 164 entries totaling
     755,699 B; the largest is `fonts/Geist-Bold.ttf` at 128,848 B. A 2 MB
     `file(SIZE)` configure-time check has ~15x headroom today and would have failed
     on the 32 MB CJK collection. Not implemented: it changes the series' shape, so
     the owner decides whether it belongs in p15 (amend + force-push) or as a p16;
   - make the interface-font setting reach ImGui's primary face (needs a font-file
     resolution for a family, or restricting the choices to bundled faces);
   - subset the 32 MB collection if binary size becomes a review objection (it is a
     full CJK collection; subsetting risks missing glyphs in arbitrary layer names);
   - the catalogs carry 248 pre-existing unfinished entries. The new strings were all
     translated; the old debt was not addressed.
5. **Sending — decided and done.** PR #36 is open (one PR, 15 commits). Watch for
   maintainer feedback; do not add the optional improvements to the series tip.

---

## 8. Quick state check (safe commands)

```bash
cd /home/gambot/dev/AnimeEffects
git status --short                     # " M notes.md" + "?? HANDOFF-UPSTREAM-2026-11-15.md"
git worktree list                      # main, audio, bugfix, reconcile
git ls-remote origin 'refs/heads/contrib/2026-11-p*' | wc -l   # 15
git ls-remote origin 'refs/heads/archive/*' | wc -l            # 38
gh pr view 36 --repo p-yukusai/AnimeEffects --json state       # OPEN
df -h /home                            # >= 10 GB; ~34 GB after the 2026-11-16 cleanup
pgrep -af 'ninja|cmake --build'        # must be empty before building
```

If anything in the working tree other than `notes.md` is modified in the main
checkout, stop and find out why; the phase work belongs on the branches.
