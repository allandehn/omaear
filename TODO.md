# TODO

Planned work and ideas for OmaEar.

## Open

- [ ] **Shelf right-click menu** — The menu stays where it opened, shows the podcast's name as a title, and every action stays tied to that podcast even if the Shelf reorders underneath; it closes if that podcast disappears.
- [ ] **In progress page** — A page listing every started but unfinished episode across all podcasts (newest listened first), with the same covers, keys and right-click menu as the Queue; Enter resumes where you left off.
- [ ] **Plain-text episode rows (#48)** — Set `textFormat: Text.PlainText` on the title/description `Text` items in `ShowView.qml` and `QueueView.qml` so decoded show notes cannot be parsed as HTML.
- [ ] **Search apostrophes (#48)** — `LibrarySearch::fold` does not map typographic apostrophes (`’` / `&rsquo;` → U+2019) to a straight `'`, so a typed query like `don't` misses titles that were decoded to a curly quote.
- [ ] **Library open failure is silent (#48)** — If `Library` fails to open, `main.cpp` returns exit code 1 with no message, even though `Library::error()` has the reason. Print it to stderr (and a notice if possible).
- [ ] **Explore Subscribe leaves a stale nav index (#47)** — `ExploreView.previewItems()` drops a button when it becomes `busy`, so keyboard focus can land on the wrong control after preview Subscribe turns busy.
- [ ] **Cancel refresh (undecided)** — A small × on the "Updating N of M…" status pill, calling `backend.stopRefresh()` (still in the code). Undecided: backend ready, UI not built.
- [ ] **Nav UI test flakes on a fresh box clone** — Two Explore checks fail intermittently under `QT_QPA_PLATFORM=offscreen` in a clean clone on the box (timing); the same run passed on the Beelink.
- [ ] **Old player after the #45 app-id rename** — A pre-rename background player (`com.github.allanjorch.podcast` / `.Player`) may still be running after the upgrade; OmaEar already warns and refuses to start until it is quit (`pkill -f podcast`). Check whether one is still lingering.
- [ ] **“Updating…” does not show on launch** — Launch auto-refresh is a quiet run: `Backend::maybeAutoRefreshOnLaunch()` sets `m_launchRefresh` around `refreshAll()`, `enqueue()` copies that into `m_runQuiet`, and `updateRunStatus()` returns without setting the “Updating…” status (`src/backend.cpp`). The status pill also treats `backend.refreshQuiet` as not busy (`qml/Main.qml`). A `paralleltest` check expects “launch refresh shows no progress pill.” If the text should appear on launch, that quiet path is what to change.

## Nice to have

- [ ] **Status-pill job kind from the backend** — Have the backend tell the pill whether a message is busy, done or an error, instead of matching the status string.
- [ ] **Fisheye by folding** — In long episode lists, episodes near the playing one stay full rows; older ones fold into month headers that open step by step as you scroll toward them (title, then title + date, then full row); positions never jump, so clicks stay instant. From Design Champ's design wander #22 (Furnas 1986 fisheye views, Cockburn 2008 review): fold distant detail in fixed places rather than magnify Dock-style.

## Post-release (0.5.0)

- [ ] **SQLite FTS5 search** — Replace the full in-RAM show-notes search index with SQLite FTS5 for lower RAM and faster first search on large libraries.
- [ ] **Compiled QML (CMake + `qt_add_qml_module`)** — Migrate from `qmake6` to CMake with compiled QML bindings and stripped/LTO release builds.
- [ ] **`libmpv` playback engine** — Replace `QMediaPlayer` + `GrowingMediaDevice` + external `pipewire -c` mono filter-chain with `libmpv` (native HTTP range seeking, caching, speed, and mono downmix).

## Done

- [x] **Steady refresh button while busy** — While feeds update, the Shelf and show-page Refresh buttons keep their normal refresh glyph, dimmed like a disabled control, at the same size, and absorb clicks (tooltip hidden). They no longer swap to a stop square or a Braille frame. Progress stays in the status pill (“Updating…”, then a green check or error, then auto-dismiss). Other icon-only buttons follow the same rule, except busyClickable ones (Play) stay bright and clickable. Braille remains for inline text loading and text buttons.

- [x] **Smaller binary (0.4.15)** — The release package is already stripped: `packaging/PKGBUILD` leaves makepkg's default `strip` option on (`options` only sets `!debug`), and `usr/bin/omaear` in `omaear-0.4.15-1-x86_64.pkg.tar.zst` is reported as `stripped`.

- [x] **HTML entity decoding (0.4.15)** — Thread-safe HTML 4.01 + `apos` named entity and numeric reference decoding (including Danish/Nordic letters and guillemets) in feed parsing (`src/feed.cpp`), local search (`src/search.cpp`), and a one-time idempotent SQLite migration (`migration.htmlEntitiesV1` in `src/library.cpp`) for already-stored shows and episodes.

- [x] **Transient surfaces & themed input menus (0.4.15)** — Themed Cut/Copy/Paste/Select All right-click menu on text inputs (`AppTextField` / `TextFieldMenu`, Qt 6.9+); live `shell.toml` + `~/.config/omarchy/shell.toml` tokens and Hyprland `animations:enabled` (`reduceMotion`) across menus, popups, dialogs, and tooltips; global `Space` play/pause shortcut blocked while menus/popups are open; fixed-proportion scrollable Explore preview card; Explore cover hover metadata tooltip (`Latest · N episodes · Category`) centered under the settled pointer with a 400 ms dwell timer and 80 ms / 100 ms fades; monospace Braille `BusyMark` replacing `Material.BusyIndicator` (fixed-width busy buttons, Play/Pause stays clickable while buffering, non-clickable busy buttons swallow clicks).

- [x] **Instant pages everywhere** — Unified all page covers (`EpisodeView`, `QueueView`, `NowPlaying`, `PlayerBar`, and `Backend::openShowCover`/`openEpisodeCover`) onto memory/disk-thumb cached `CoverImage` + `image://covers/`, skipped redundant `prewarmCovers` / `syncEpisodeModel` work for warm shows and direct `openEpisode` opens, resolved `LibrarySearch::scopeTitle` without eager indexing, deferred `SearchView` index warming past first paint, cached linkified notes and scroll offsets in `EpisodeView`, and added `CoverCache` page-switch timing + `uitest` checks (`OMAEAR_UI_TEST_INSTANT=pages`).

- [x] **Fewer idle wakeups** — Replaced the 500 ms `pollPlayer()` timer with event-driven `StateChanged`/`PositionChanged` D-Bus signals + `QDBusServiceWatcher` ownership tracking, replaced the 2 s `/proc/self/exe` polling timer with `QFileSystemWatcher`, and replaced Theme's 1 s `hyprctl` poll with Hyprland `.socket2.sock` `configreloaded` events. Zero repeating `QTimer`s while idle.

- [x] **Mark all podcasts played** — Available from the Shelf empty-space menu, podcast right-click menu, and top-right `⋯` menu (`backend.totalUnheard > 0`), backed by `markLibraryPlayed()` behind a destructive Cancel-default confirmation dialog.

- [x] **SQLite tuning** — WAL pragmas (`synchronous=NORMAL`, `temp_store=MEMORY`, 8 MB cache), covering indexes on `episodes(show_id, published_at DESC, id DESC)` and `episodes(show_id, played, published_at DESC)`, a `MATERIALIZED` CTE for `Library::shows()` (10.7 ms → 0.08 ms on a 13,000-episode fixture), targeted `showUnheard()`/`showFeedUrl()` lookups, a single `JOIN` for `queue()`, `EXISTS` for `dequeuePlayed()`, single-transaction `removeAllShows()` and `setUpdateCache()`, a one-time flag on the legacy cover-path migration scan, and skipping redundant or no-op Shelf reloads on 304/episode refreshes.

- [x] **Steady refresh status** — While a refresh is running, the status pill keeps a still refresh icon and the “Updating…” text; the icon does not spin. Navigation animation only glides the keyboard ring (it does not control a refresh spinner). The Shelf and show-page Refresh buttons still turn into Stop for the run.

- [x] **Cheaper feed refresh** — Each feed's ETag and Last-Modified are stored and sent back, and a 304 ends that feed's refresh (one tiny write). A changed feed is parsed on a worker thread and stops after 20 known episodes in a row, but only for a newest-first, fully dated feed; undated, oldest-first or oddly ordered feeds are read whole. New and changed episodes go in with one SQLite transaction per feed; unchanged rows are not rewritten. Feeds with no new episode for 14+ days are skipped for 6 h to 3 days after a check (refresh all and launch only). Refreshing one show, adding a feed, importing and Ctrl+click always fetch and parse everything, and so does the first refresh after a week.

- [x] **Explore behaves like the Shelf** — Find new podcasts uses the Shelf's cover lift with soft shadow, the same keyboard ring (gliding with Navigation animation on, static with it off) and hover = key focus with no shade on the art. Its gallery follows the Shelf's column setting, so covers have the Shelf's size, and Ctrl+wheel, Ctrl+= / Ctrl+- and Ctrl+0 size it too. The ring, shadow and sizing code is shared (`CoverRing`, `CoverShadow`). Not carried over: the eye (nothing to filter), the list view (the Gallery/List switch lives in the Shelf's ⋯ menu and Explore has none), the caught-up veil.
- [x] **Explore cover cache, done right (#17)** — Chart covers keep their URL when the feed lookup fills in the rest, so a second visit to a region hits the disk cache. The last six regions' decoded covers are kept within the RAM budget, covers seen this session appear at once, and only new ones fade in.
- [x] **Right-click menus like Omarchy 4.5 (#16)** — Menus take Omarchy 4.5's popup card: 1 px border, the live Hyprland rounding, 28 px rows, 8% hover fill, accent keyboard cursor and check marks, dimmed disabled rows, and colours from the theme's `[popups]` (with `~/.config/omarchy/shell.toml` on top), reloaded live on a theme switch. The Shelf menu lists Gallery and List with a check mark; the Explore region picker and speed popup use the same look.
- [x] **Dialogs like Omarchy 4.5 (#16)** — Dialogs get a 70% scrim (click cancels), a card of at most 370 px with an accent border, theme-rounded 88×34 buttons (Cancel left, confirm right, urgent red for destructive ones) and Esc/Left/Right/Tab/h/l keys. Single Unsubscribe and Clear queue start on the confirm button; Unsubscribe from all and Mark all as played start on Cancel.

- [x] **Release from an exact merged commit (0.3.1)** — `scripts/release.sh --preview | --validate | --publish --sha <40-hex> --version X.Y.Z`: never commits or pushes `main` (no admin bypass), signing key only for `--publish`, refuses an existing tag, release or package before any write, and `--publish` needs an explicit `--repo-db` mode. UI tests in the release run use throwaway fixtures, never a copy of the real library. `scripts/release-flow-test.sh` covers it with mocks, and `--real-tools` with real makepkg, repo-add and gpg.
- [x] **Keyboard and mouse input modes (0.3.1)** — Keys switch to keyboard mode (ring shows), a real mouse move switches back. Tab/Shift+Tab move between top bar, page and player bar, remembering each area's last item. h/j/k/l work like the arrows (not while typing). Grid arrows always use the rows mode (Up/Down stay in their column; the ⋯ menu choice was removed), and the ⋯ menu keeps Navigation animation (gliding ring and refresh spin). The cover lift is always on. Headless nav checks run with `tests/nav-feeds`.
- [x] **Episodes page like the shelf (0.3.1)** — Shelf-style focus ring, two-column key navigation (cover and text), a top bar with eye, refresh (this show), + and a ⋯ menu, and Search episodes from a show's menu is scoped to that show.
- [x] **Theme shapes (0.3.1)** — Corner radii follow Hyprland's live `decoration:rounding` (cards and panels R; buttons, chips, menus and tips min(R, 4)), plus an urgent colour; covers, icons and list rows follow it too. Bar, pill and dim tints are derived from the live theme colours in OKLCH, so hue and perceived lightness hold across theme changes.
- [x] **Lighter covers (0.3.1)** — Player-bar, episode and Explore covers are decoded at display size, and Explore keeps the previous region's covers within a small RAM-sized budget (2% of free memory, 8–32 MB).
- [x] **Cleaner Info page (0.2.0)** — Only what hovering can't tell you: Keys, Search, Artwork and Hidden tricks under bigger section headers; tooltip-covered items and the separate right-click lines are gone (one line now says which things have menus), and the "Info" title is dropped.
- [x] **New GitHub home (0.1.10)** — OmaEar moved to github.com/allandehn/omaear. Links, the installer, the update check and the package point there, and upgrading rewrites the [omaear] Server line in pacman.conf to the new address (old links still redirect).
- [x] **Menus instead of Mark buttons (0.2)** — One episode menu (Play now / next, mark played, newer, older, unplayed, queue, mark all) on Episodes rows and art; the player-bar art gets a trimmed variant with Pause / Resume; art menus with Mark as played on details and Now Playing; Mark all as played on the shelf cover menu. Mark / Unsubscribe / mark-all buttons left the top bars and player bar. Now Playing notes get clickable links and timestamps. Unsubscribe from all (two confirmations) in every shelf menu, including a new empty-space menu.
- [x] **Menus and popups (0.2)** — Volume and speed popups share the context-menu look (square corners, same border and highlight). Clicking outside any menu or popup closes it and the click goes through (Back, the next right-click); menus also close on page, layout or dialog changes and when the window loses focus. Mono button tip shows the state: Mono / Stereo.
- [x] **Decluttered shelf top bar (0.2)** — Eye, Refresh and Queue stay; gallery/list, Search, Find new podcasts, Add feed, Import, Export OPML (new, OPML 2.0) and Info move to a ⋯ menu (update dot on ⋯). Empty-space menu gets Add, Import, Export.
- [x] **Queue visibility** — Queue mark on episode art (lists and search) with "In queue (#n)", "In queue, #2 of 5" on episode details, and Previous / Next in the queue in the player bar and on Now Playing (always shown, dimmed when there is nowhere to go, "Up next / Previous: …" tips).
- [x] **Autoplay toggle** — Autoplay button with its own icon in the player bar, on Now Playing and on the Queue page; autoplay only decides what happens at the end of an episode.
- [x] **Mark played stops it** — Marking the playing episode played (any path) moves on in the queue with autoplay on, otherwise stops and hides the player bar (Now Playing steps back); played episodes leave the queue.
- [x] **Now Playing layout** — Size-tiered transport row (Play largest, seek, then Previous / Next) with volume, speed, autoplay and mono below; notes scroll in their own box and never run under the player bar.
- [x] **Speed presets** — 0.75×, 1×, 1.25×, 1.5×, 1.75×, 2× (older speeds snap to the nearest), fixed-width tabular labels; the Now Playing speed opens the same picker as the player bar.
- [x] **Scroll-wheel volume and speed** — Wheel on the buttons and popups, moving the slider or list highlight in the wheel's direction.
- [x] **Status pill** — Refresh progress and messages float above the player bar instead of shifting page content; repeated messages show every time.
- [x] **Popup timing** — One shared fade for menus, popups and dialogs; choosing a menu item closes the menu at once.
- [x] **Smoother launch** — No window bounce or cover stretch on start (fixed scale on Wayland), sharper Back icon, refresh progress counter.

- [x] **Keyboard-first** — Arrows, Tab/Shift+Tab and Enter on every page (main page, episodes, details, Queue, search, Explore, Now Playing), with a quiet focus ring and focus restored on Back.
- [x] **Search: episodes within library** — Magnifier or Ctrl+F searches titles and show notes of every subscribed episode as you type (all words must match; title matches first, then newest; matches in bold). Click opens details, play over the art, right-click for the episode menu, Enter opens the top result. The globe button takes the same words to Find new podcasts.
- [x] **Refresh-all UX** — While refresh is in progress, gray out all shows that are more than “caught-up dim.” After refresh finishes, restore each show’s dim/full-lit state from played status. If refresh fails, recover a functional shelf. Animate the refresh icon while in progress; return it to the base icon on failure.
- [x] **Episode detail: web links** — Underline obvious web links in episode detail; open them in the system default browser.
- [x] **Episode detail: timestamps** — Recognize timestamps in episode detail; a click seeks the progress bar to that time and starts playback immediately, staying on the detail page.
- [x] **Main gallery columns** — Enforce min 1 column, max 10 columns.
- [x] **Artwork force-reload** — Ctrl+Left-click on the refresh button forces artwork reload.
- [x] **Eye-toggle filter** — Independent Main vs Episodes; open = show all, closed = unplayed only; persist preferred setting.
- [x] **Playback architecture** — The detached player over D-Bus stays the single play/pause/seek service, with a shared scrubber component.
- [x] **Header action order** — Empty shelf: Add feed and Import OPML only. Marking and unsubscribing live in right-click menus, not the top bars.
- [x] **Last-refresh indicator / skip auto-refresh** — Indicate when last update/refresh ran; if within ~30 minutes of last refresh, skip automatic refresh on launch (manual refresh still allowed).
- [x] **Small windows** — In a small window, keep the player controls and progress, and let the rest step aside.
- [x] **Scrubber time tooltip** — Show the time while hovering or dragging the scrubber, in the player bar and Now Playing.
- [x] **Faster mouse-wheel scroll** — About 2× wheel speed (FastWheel).
- [x] **Quiet scrollbar** — Minimal dynamic scrollbar (QuietScroll) on shelf and episode lists that tracks loaded content.
- [x] **Scroll look and feel** — Smooth wheel scrolling, a comfortable step size, and a draggable scrollbar that hides when idle.
- [x] **Add-feed URL dialog** — Restyle the add-by-URL dialog to match the rest of the app.
- [x] **Search: online podcast directory (Explore)** — Find podcasts out there (iTunes directory, top chart), preview and subscribe.
- [x] **Queue** — Add episodes to a queue, play from it, reorder, and remove.
- [x] **Page navigation** — Browser-style back/forward history; mouse side buttons, Alt+Left/Right.
- [x] **Now Playing art** — Ctrl+wheel resizes the cover (20–100%, saved, Ctrl+0 resets) without flicker; right-click Copy / Save artwork… / Copy image URL on Now Playing art and shelf covers.
- [x] **Explore: publisher link** — On an Explore podcast preview, make the publisher subtitle (e.g. "DR", "RADIO IIII") clickable to run a new search showing that publisher's podcasts.
- [x] **Update dot on ⓘ** — Show a small dot on the Info button (now on the shelf ⋯ button) when an update is available (after an update OmaEar restarts itself and resumes playback), so people notice without opening the Info page.
