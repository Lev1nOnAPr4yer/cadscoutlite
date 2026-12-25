# CADscout (Qt6 + OpenCASCADE, Windows)

## Rule: rebuild after every code change
After any prompt in which you change source, CMake or resource files, build before finishing and report whether it
succeeded. On Windows: `cmd /c build_all.bat` from the project root (builds CADscout and stages `build\package\CADscout`; if the exe
is locked because the app is open, tell the user to close it). Without Windows (e.g. a cloud session): push to `main` and
check the GitHub Actions run of `.github/workflows/build.yml` (it also publishes the zip, see "GitHub build" below).

## About the user
Not a software engineer: explain results in plain language and avoid jargon.

## Project summary
A Windows desktop app for viewing 3D CAD models (STEP and other formats). Written in C++17 with Qt 6 (window/UI)
and OpenCASCADE 8 (reads CAD files and turns surfaces into triangles). Libraries come from vcpkg (`vcpkg.json`,
`vcpkg_installed/`). This fork builds **CADscout.exe**. Notes below about a separate Full edition describe its history.
- **CADscout.exe** – minimal frameless window (no Windows title bar: own top bar with "CAD**scout**" at the left,
  the file name in the middle, min/max/close buttons, resize grips; `MainWindow::buildWindowControls`/`TitleLabel`),
  icon-only toolbar, view cube in the bottom-left corner (since 0.7.0), section view button in the bottom-right corner
  (0.10.0; the Snapshot, Isometric and Perspective buttons that were there were removed on the user's request: Ctrl+C and the
  file name menu still make snapshots, the cube gives the standard views, and perspective is Settings > General "View",
  `view/perspective`, default off = parallel). Parts tree at the left (0.16.0, see Notes). The Fit and Edges
  buttons are still created by the code but hidden (left from the shared edition code).
  Windows snapping (0.11.2, user: dragging to the top edge did not maximize): Qt gives a frameless window only `WS_POPUP`, and
  Windows snaps only resizable windows, so `WindowsIntegration::allowSnapping` adds `WS_THICKFRAME | WS_MAXIMIZEBOX |
  WS_MINIMIZEBOX | WS_SYSMENU` (called from `MainWindow::event` on WinIdChange/Show). Qt answers WM_NCCALCSIZE with 0 for
  frameless windows (no visible frame) and keeps their frame margins at 0 while the window and client sizes are equal, and
  limits a frameless maximize to the work area (checked in the Qt source, not yet on the user's PC).

How it works:
- `main.cpp` – sets up OpenGL 3.3, reads command-line options: a file path, `--screenshot <file>`, `--tree`,
  `--click x y` (the last three are for testing).
- `MainWindow` – toolbar, tree, status text, drag-and-drop, loads files on a background thread.
- `StepLoader` – `loadModelFile` reads the file (format picked by extension, PLY has a hand-written reader), keeps
  colours and the assembly tree, meshes surfaces at Fast/Balanced/High quality, and returns a `Model`
  (triangle batches per colour, parts, tree nodes, edge lines, bounds).
- `Viewport` – OpenGL drawing, camera (orbit/pan/zoom, perspective/orthographic), click-to-select a part
  (picking via an off-screen buffer), gradient background, light/dark theme.
- `ViewCube` – clickable orientation cube in the bottom-left corner (Z is up; user request 0.7.0, "like Siemens NX"): a
  click on a face, edge zone or corner zone calls `Viewport::setViewDirection`, which turns the camera there smoothly
  (`viewAnim_`, 350 ms slerp of the orientation plus the fit target/distance from `fitValues`; stopped by a mouse press,
  the wheel or `fitToView`). The cube follows the view through `Viewport::orientationChanged`. Since 0.8.0 the faces have no
  text, and hovering lights up every zone that gives the same view (`ViewCube::zoneVector`: an edge zone on both faces of
  the edge, a corner zone on all three faces), because clicking either side of an edge gives the same 45° view.
- Orbit pivot: an orbit turns around the surface point under the cursor where the button went down (`beginDrag` /
  `pickPoint`; model centre when the press is on empty space). The user asked for this ("like STAR-CCM+") in 0.7.0 although
  it already worked that way, so a marker was added: while an orbit moves, `paintGL` draws a small orange ring at `pivot_`
  (QPainter over the GL picture; not in snapshots). 0.8.0: the user found the free rotation odd (moving the mouse in circles
  tipped the model over, needing Ctrl+drag roll to fix), so the default orbit is now a turntable: sideways = turn about the
  world Z axis through the pivot (sign flipped when the view is upside down, `orbitSign_`), up/down = tilt about the screen's
  horizontal axis. Settings > Controls "Orbit style" (`Controls::turntable`, `controls/turntable`, default on) brings back
  the free rotation.
- Up axis (0.15.0; user: a housing along Y tumbled when orbited with Y pointing up, because the turntable always turned about
  Z): `Viewport::upAxis_` (Z by default, any of +-X/Y/Z) is what the turntable turns around and what the cube's views stand on. It
  is chosen with the "Up X Y Z" row below the view cube (`ViewCube::upRect`; click = standard slanted view standing on that
  axis, fitted; clicking the current one again turns the model upside down, shown as "-Y"), or by rolling the view
  (Ctrl+drag) until an axis is within 12 degrees of vertical (`settleRoll`: it snaps exactly upright and becomes the up axis;
  the current axis is preferred, axes pointing at the viewer do not count, not with free rotation). Kept while browsing with
  "Keep view" and on reload; a newly opened file (view reset) goes back to Z. Not saved. Cube faces never change it.
  Checked with simulated drags on a real housing in the Linux test build.
- Mouse drags (both apps): the mode (orbit / pan / zoom) is re-checked on every mouse move (`Viewport::mouseMoveEvent`), so pressing
  or releasing Shift/Ctrl/Alt while the button is held switches mode at once, as in SolidWorks (`beginDrag` re-sets the pivot).
- `Controls.h` – mouse bindings, saved with QSettings. Default since 0.5.0 = the old "classic" layout (left = orbit,
  right = pan, middle = zoom, Ctrl+left = roll); the CAD/Classic preset buttons were removed on the user's request (single
  bindings are still changed with the pencil in Settings > Controls).
- `SettingsDialog` – searchable settings for mouse controls and mesh quality.
- `Icons.h` + `resources/icons/` – Tabler SVG icons (MIT), recoloured for the theme.

Packaging: `CMakeLists.txt` defines the target `CADscout` and the install component `CADscout`, which copies the exe, the
needed DLLs, `platforms/qwindows.dll`, the Microsoft C++ runtime DLLs (`InstallRequiredSystemLibraries`, so no Visual C++
Redistributable is needed) and the licence files. The program is distributed as that folder, zipped (no installer).

GitHub build (`.github/workflows/build.yml`, Windows runner): on every push to `main` (or "Run workflow" by hand) it
clones vcpkg at the pinned commit `VCPKG_COMMIT` (OpenCASCADE 8.0.1, Qt 6.12 at the time), builds the libraries with the
release-only triplet `ci/triplets/x64-windows-release.cmake` (kept with actions/cache; the first run takes 1-2 hours,
later runs minutes), builds `CADscout`, installs the `CADscout` component, uploads it as an artifact and replaces the
GitHub release `latest` ("Latest build") with `CADscout-<version>-windows.zip`. To update the libraries, change
`VCPKG_COMMIT` (and regenerate `THIRD-PARTY-NOTICES.txt`).

## Updates
- Keep the stable GitHub release tag `latest` and the asset name `CADscout-<x.y.z>-windows.zip`. Bump
  `vcpkg.json` before publishing changed code. The notice compares numeric versions, not commit dates.
- `src/Updates.cpp` uses QSettings for the last available and notified versions. `updater/Update.cs` runs
  separately from the viewer, verifies the digest and staged file list, and backs up the old files for rollback.
  Update the allowed package filenames in the helper **before** shipping any new file type or subfolder.
  CI tests the ZIP in an isolated folder before publishing.

## Name
- The app is called **CADscout** (tagline "CAD & 3D print file viewer"). On first launch, `main.cpp` imports the previous viewer settings if the new profile is empty.
- `README.md` describes the project for GitHub: keep its format list and build steps in sync when they change.

## License and distribution
- CADscout is free (never sold) and MIT-licensed (`LICENSE`, "CADscout contributors"; no personal name). Third-party licenses
  are in `THIRD-PARTY-NOTICES.txt`, generated by `python tools/make_notices.py` from the vcpkg license files: **regenerate it
  whenever a library is added or its version changes**. Both files are embedded in the app (`resources/legal.qrc`, shown
  in the About window, `src/AboutDialog.cpp`: info icon in the toolbar, shortcut F1; it is
  not part of Settings) and installed next to the programs (`CMakeLists.txt` `install(FILES ...)`).
- Qt is used under the LGPL v3 and must stay separate, replaceable DLLs (never link it statically). Same for OpenCASCADE
  (LGPL 2.1 + OCCT exception: keep the "uses Open CASCADE Technology" notice).
- Donation links are on GitHub only. Keep the About window free of donation buttons.

## Versions and git
- The project is a git repository (branch `main`). `build/` and `vcpkg_installed/` are generated and ignored (`.gitignore`).
- GitHub: public repository (remote `origin`). The GitHub CLI is installed
  (`C:\Program Files\GitHub CLI\gh.exe`) and logged in. **Push only when the user asks**; push tags too
  (`git push origin --tags`) after a release tag.
- **No personal details in the repository**: commits use the anonymous identity `CADscout <noreply@cadscout.invalid>`
  (set locally in this repo on purpose; do not change it) and sample files/commit messages/docs must not contain the
  user's name, email, Windows user name or local paths. The repository address contains the GitHub account name; that cannot be avoided. Accepted exceptions (public
  anyway): the donation page names in README.md and `.github/FUNDING.yml`. Add no other personal details.
- **Commit only when the user asks.** Use short plain messages and end them with the attribution line from the session
  instructions. Never push anywhere unless asked.
- **The version number lives only in `vcpkg.json` (`version-string`, x.y.z).** CMake reads it from there: the apps show it in
  the Settings window footer and `build\version.txt` get it. Do not type the number anywhere else.
- To release: 1) change `version-string` (new feature = middle number, bug fix = last number, big milestone = first number),
  2) run `build_all.bat`, 3) commit, 4) tag the commit `vX.Y.Z` (`git tag -a vX.Y.Z -m "..."`). A published release can then
  always be rebuilt from its tag; a fix to an old version is made from that tag.
- Current version: see `vcpkg.json`.

## Notes
- Model cache (both apps, `src/ModelCache.*`, Settings page "Cache"): loads that took at least the "Minimum load time" (0-30 s,
  default 0 s, `cache/minSeconds`) are saved as finished models
  (triangles, edges, tree) in `%LOCALAPPDATA%\CADscout\<app>\cache\models`, key = path + size + modification time + quality +
  cache generation (preserved across compatible updates), default limit 2 GB (500 MB / 1 GB / 2 GB / 5 GB, QSettings `cache/enabled`,
  `cache/limitMb`), least recently used deleted first, the newest entry is always kept. Measured: 24 MB STEP -> 25 MB entry,
  56 MB -> 62 MB, 94 MB -> 147 MB; reopening takes about 0.01 s plus drawing. The status bar says "(from cache)". "Open cache folder" (`ModelCache::openFolder`)
  looks up the folder's real place first (`GetFinalPathNameByHandleW`, backup: `%LOCALAPPDATA%\Packages\<family>\LocalCache\Local\...`
  via `GetCurrentPackageFamilyName`), because in the Store package Windows redirects AppData and Explorer cannot see the path
  the app uses. Not yet tested inside the package. If `Model` or
  the stored layout changes, change the cache generation (`kCacheGeneration`) and magic (now `CSC5`) in `ModelCache.cpp`.
- Project information panel (both apps; `InfoPanel`, `InfoSection.h`, built in `read3mf`/`describeProject` in `ExtraFormats.cpp`): a
  small tab at the top right of the view (key I, Esc closes) opens a side panel with the 3MF's own information in foldable sections:
  Project (application, dates, title, designer, ...), Printer, Print profile (from `project_settings.config`), Filaments (type,
  vendor, profile, diameter, density, cost, bed temperature, used or not), Plates, Objects (folded at first), Slicing result (sliced
  files: time, weight, filament use per plate, warnings; otherwise "not sliced"). The panel and its tab always keep the mouse wheel
  (`WheelKeepingBrowser`, event filter on the tab), so scrolling at the end of the list never zooms the model behind it.
  Only 3MF files with such data have the tab. Arrays
  with several entries per filament (e.g. `nozzle_temperature` on the P2S) are skipped. The slicing result keys
  (`<filament used_m used_g>`, `<warning>`) are only tested on `samples/sample_bambu_synthetic.3mf`, not on a real sliced file.
- STEP loading speed (`StepLoader.cpp`): OpenCASCADE's built-in shape repair (87% of the translate time, one core) is switched off
  and `Builder::healParts` runs the same default repair for every distinct part on all cores, then carries the face colours over.
  Needs `Runtime.Tolerance` (set to 1e-5 mm). Results match the old path within ~0.02% of faces. `CADSCOUT_TIMING=1` prints the
  time of each stage; the removed `make_sample` tool (in git history) wrote big test STEPs. Tried and dropped: adding only pcurves
  (curved faces then fail to mesh).
- Source in `src/`; `tools/make_notices.py` writes THIRD-PARTY-NOTICES.txt.
- All test models live in `samples/` (one per format: stp, igs, brep, stl, obj+mtl, ply, wrl). Keep new sample
  files there (they were made by the removed `make_sample` tool, see git history).
- Qt in this build has no PNG support: screenshots from `--screenshot` are BMP.
- Formats loaded: STEP, IGES, BREP, STL, OBJ, PLY, VRML, glTF/GLB, 3MF, DXF (see `loadModelFile` in
  `src/StepLoader.cpp`). glTF uses OpenCASCADE's reader (needs the `rapidjson` feature in `vcpkg.json` and `TKDEGLTF`).
  3MF and DXF (ASCII only; 3D faces/meshes plus 2D lines, circles and arcs; no blocks/INSERT, splines or ACIS solids)
  are read by our own code in `src/ExtraFormats.cpp`.
- Test files: `samples/sample.glb`, `sample.3mf` and `sample.dxf` were made by a throwaway Python script.
- Multi-part samples: stp, igs (3 parts), obj and wrl (house of 3 parts), glb (2), 3mf (2), dxf (3: two colours + lines).
  STL, PLY and BREP hold one object only.
- One-object formats (`isSingleObjectFormat` in `StepLoader.cpp`: STL, PLY, BREP): `Model::singleObject` (the
  tree that used it was Full only).
- VRML: the OpenCASCADE reader must get `SetFileLengthUnit(1.0)`; unset it is -1 and mirrors the model. VRML colours and
  per-shape parts only work for top-level `Shape` nodes (not shapes nested inside `Transform`).
- Bambu Studio / Orca Slicer 3MF (`read3mf` in `src/ExtraFormats.cpp`): detected by `Metadata/model_settings.config`.
  Each object lives in `3D/Objects/object_N.model` (`p:path` components); a part's `id` equals its component's `objectid`;
  `extruder` = filament number (1-based) into `project_settings.config` `filament_colour`; plates come from `<plate>`
  blocks (`plater_id`, `model_instance`); per-triangle `paint_color` is decoded (split triangles use the dominant filament);
  print time/weight only exist in sliced files (`slice_info.config` `<plate>` with `prediction`/`weight`). Tree = plate ->
  object -> part; summary goes to `Model::extraInfo` (status bar). Verified on a real unsliced Bambu Studio 2.8 project
  (2 plates, 8 objects, 2.8 M triangles loads in ~2 s, ~660 MB peak); the sliced-file keys, `paint_color` and
  `firstid/lastid` paths are only tested on `samples/sample_bambu_synthetic.3mf` (made by a script, not by Bambu).
  3MF object files are parsed with a small custom XML tokenizer (the files are huge); keep it fast.
- Settings window: "Controls" and "Shortcuts" use `BindingTable` (in `SettingsDialog.cpp`), a code-editor-style table
  (pencil | Command | Keybinding as key caps | When | Source). Controls rows Orbit/Pan/Zoom/Rotate view (roll) are editable (pencil opens
  `editBinding`; the values live in hidden combo boxes so `controls()`/`apply()` are unchanged). Shortcuts is a fixed,
  read-only list: update it by hand when a shortcut is added in `MainWindow.cpp`. The top search
  box also filters table rows.
- Print plate (virtual bed under the model, `Viewport::rebuildPlates` / `drawPlates`, setting in `PlateSettings.h`,
  Settings page "Print plate": Automatic / Custom size / Hidden). Automatic: Bambu/Orca 3MF carry the bed in
  `project_settings.config` `printable_area` (polygon, mm); plate i sits at `(col*W*1.2, -row*D*1.2)` with
  `cols = round-up of sqrt(n)` (grid and 1.2 gap confirmed in Orca source `PartPlateList::compute_origin`; the column rule
  is from memory, only checked for 2 plates). Other formats have no bed information, so Automatic shows nothing; Custom
  puts one W x D plate centred under the model's footprint at its lowest point. Plates are translucent, never write
  depth and are not part of picking. Settings are in QSettings group `plate` (`mode` 0/1/2, `width`, `depth`).
- Click popups, Bambu/Orca files only (both apps): clicking a file print plate shows a card with the plate name and print
  time ("not available" when the file is not sliced); clicking a part shows its object name and the filament it is
  printed with (swatch, number, type, colour). Plate hit-test is a ray/plane test in `Viewport::plateAt` (only when no
  part is under the cursor); parts carry `Part::object` / `Part::filaments`, plates `PlateShape::name/printSeconds`.
  Painted multi-colour parts are split per filament, so each piece reports one filament. The card (`popup_` in
  `MainWindow`) closes on the next mouse press, Esc or opening a file. Test it with `--click x y` (view coordinates).
- Status bar: a real bar along the bottom of the window (`status_` in `MainWindow`, set with `setStatus`), in both apps.
  It shows loading/failed messages, the selected part name and model info; long text is shortened with "..." and
  the full text is in the tooltip. Model info for CAD files: "Loaded in X s · N faces · M triangles"; for Bambu/Orca
  projects: "Loaded in X s · printer · nozzle · N plates · N filaments" (`Model::extraInfo`, filaments = used by the objects).
  Plate print time/weight (sliced files) is only shown in the tree plate names.
- SolidWorks (.sldprt/.sldasm) is intentionally NOT supported: the format is closed, OpenCASCADE has no reader and
  FreeCAD (portable or not) has no SolidWorks importer. `formatOf` shows a message asking the user to export STEP.
  Supporting it for real would need a commercial toolkit (CAD Exchanger SDK, HOOPS Exchange, ...) run as a helper
  process on the loader thread, converting to a temporary STEP file before `loadModelFile` continues.
- glTF/OBJ/VRML files that are Y-up are not rotated to Z-up (only glTF is converted).
- `resources/logo/app-icon.png` (cropped square, transparent) is the source of the program icon (`resources/app.ico`, sizes 16-256, built by hand with Pillow; `resources/app.rc` puts it into the exe). If a PNG is replaced, regenerate its .ico.
- `main.cpp` checks at start (`openGlAvailable`) that an OpenGL 3.3 context can be created; if not it shows a plain message and exits
  instead of failing silently. The message dialog itself was not seen in a test (no PC without OpenGL 3.3 available).
- Folder browsing (`MainWindow.cpp`): Left/Right arrow keys open the previous/next model file of the current
  file's folder (`browseFolder`, natural name order, wraps around; QSettings `browse/arrowKeys`, default on, switch in Settings >
  General); a small arrow right of Open lists the last 8 files (`recentFiles`, `showRecentMenu`, deleted files are dropped);
  the separate memory cache prepares up to three neighbouring models on either side (512 MiB geometry budget);
  the window size/position is remembered (`window/geometry`, saved in `closeEvent`); the status bar ends with the model size
  "W x D x H" (unit "mm" only for stp/step/igs/iges/brep/3mf/stl). A clicked part shows its own size instead
  (`partSizeText`); files with several print plates show no overall size, because the box around all plates belongs to no part.
  Also: Ctrl+C / Snapshot in the file name menu copies the view as a picture with a transparent background (no
  background, plates or highlight; drawn offscreen at 3 times the view size with 4x multisampling and cropped to the model
  plus a small margin, so it is sharp and has no empty border; `Viewport::grabTransparentImage`, `ClipboardImage` writes a PNG by hand because Qt here has no
  PNG support, put on the clipboard as "PNG" + CF_DIBV5 with alpha; programs that read only a plain bitmap show their own
  background); F5 reloads the file keeping the camera, and the file is watched (`QFileSystemWatcher`) and reloaded by itself
  once it has stopped changing (Settings > General, `browse/autoReload`; a failed reload keeps the old model, no pop-up);
  right-click on the empty top bar, or the small arrow right of the file name (so new users find it; both open
  `showBarMenu`): Reload File, Show in Folder, Copy File Path, Snapshot, Open in New Window
  (Ctrl+N: choose a file, a second program window starts with `--new-window`, offset 40 px); Settings > General "Size units"
  mm / inch (`display/inches`, inches only where the file's unit is mm). Test registry values live under
  `HKCU:\Software\CADscout\CADscout` (QSettings turns "a/b" into a sub-key); delete test values afterwards.
- Language: English only (user request, 0.5.0). The texts stay wrapped in `tx("...")` / `tr8` / `tr8f` / `plural(n, "%1 object",
  "%1 objects")` (`src/Translate.*`), which now only fill in placeholders; the translation table, the Language setting and the
  language in the model cache key were removed (`main.cpp` deletes the old `ui/language` value). Keep using the wrappers for
  new texts. The old table (Portuguese, German, Spanish, Slovak) is in git history (before 0.5.0).
- Loading progress: a card at the bottom of the view (after 0.5 s) shows the stage (`LoadProgress` in `StepLoader.h`:
  reading, translating, repairing, meshing, preparing) and a percentage for STEP (OpenCASCADE reports through `LoadIndicator`;
  the parallel repair counts parts); Cancel or Esc sets `cancel`, the loader throws `LoadCancelled` at the next check and the
  previous model stays.
- Hide parts: right click (without dragging) in the view opens a menu (the part is highlighted while it is open): Hide, Show Only,
  Make Transparent / Make Solid, Show All, Make All Solid (`Viewport::contextRequested`, `setPartHidden`, `showOnlyPart`, `showAllParts`,
  `setPartTransparent`, `makeAllSolid`; per-part state in `Viewport::hidden_`: 0 solid, 1 hidden, 2 transparent). Hidden parts are not
  drawn, picked or copied; their edges are skipped through `Part::edgeFirst/edgeCount`. Transparent parts are drawn last at 25 %
  opacity as "glass" (see See-through drawing); clicks (left and right) pass through them to the solid parts behind. Only where no
  solid part is behind does a right click reach the transparent part itself (`pickPoint(..., includeTransparent)`), and
  the menu then offers "Make Solid" instead of "Make Transparent" (a version where the right click always hit the
  transparent part was rejected: the parts behind could no longer be right-clicked). A global X-ray (all parts, X key) existed
  briefly and was replaced by this on the user's request.
- Zip files: a .zip opens the model inside it (Open dialog, drag-and-drop, command line, recent list). One model: opened
  directly; several: a menu in the middle of the view asks which (`chooseZipEntry`); none: a message. The chosen model is
  unpacked on the loader thread to `%TEMP%\CADscout\zip\<hash of zip path + entry>\` with the zip's modification time, so
  an unchanged zip reuses the copy and the model cache recognises it (`unpackZipModel`; folders unused for 7 days are removed).
  OBJ/glTF/VRML also get the other files of their archive folder (materials, textures, buffers); side files that cannot be
  written are skipped, counted in a `<folder>.skipped` note and named in the status bar. A zip model chosen while another load
  runs opens when it ends (`pendingZip_`). The top bar shows
  "parts.zip › model.stp"; reload/auto-reload keep the chosen model (`zipEntry_`); arrow-key browsing skips zips; units come
  from the inner file. Zip reading (`ZipFile`, `zipModelEntries`, `extractZipModel` in `ExtraFormats.cpp`) reads only the
  needed parts of the archive; stored and deflate entries, no zip64 (>4 GB), no passwords. Entry names without the UTF-8
  flag are converted from the PC's DOS code page (`zipNameToUtf8`). 3MF projects use the same `ZipFile` reader.
- Review fixes: a file that fails to open restores `currentFile_` (the menus, F5 and the watcher keep acting on
  the model still shown) and remembers it in `browseFrom_` so the arrow keys step past it; the snapshot draws thick edges by
  drawing them several times one pixel apart (core OpenGL has no wide lines) and blends transparent parts with
  `glBlendFuncSeparate` so its alpha is right; cache temp files are named per process and only stale ones (15 min) are deleted.
  Final review: closing the window cancels a running load; a reload keeps hidden/transparent parts and the selected part, matched by part name; a reload compares against the
  file's size/time from when the load started (`startSize_`), so a save during a load is reloaded afterwards
  (`Viewport::setModel`), and the info panel keeps its open sections and scroll position (`InfoPanel::setSections(.., reload)`);
  a hidden transparent part comes back transparent (`hiddenWasTransparent_`); only the Description goes through `htmlToText`; the open info panel pushes the corner buttons and the loading card to its left; snapshots of
  line-only drawings always use dark lines; HTML entities of website descriptions are decoded (`htmlToText`); Qt's own
  English right-click menus are off in the info panel and the Settings search; icons are redrawn on a display-scale change
  (`MainWindow::event`); `.brp` is no longer accepted (it was in no list).
- Modern look of lists/menus/number boxes/message boxes: `src/ModernStyle.h` (app-wide stylesheet `modernStyleSheet()` set in
  `main.cpp`; `ModernComboBox` and `ModernDoubleSpinBox` draw thin chevron arrows themselves, because Qt stylesheet arrow images
  need an SVG plugin that is not shipped; `roundMenu()` for popup menus). Use these classes for any new dropdown or number box.
- `src/Formats.h` lists the model file extensions used by the UI (Open dialog, arrow-key browsing, mm units): when adding a format,
  edit it there and in `formatOf` (`StepLoader.cpp`). Buttons and scroll bars share one look in `modernStyleSheet()`
  (`ModernStyle.h`); dialogs only add small overrides (padding).
- Code review fixes (done): line-only models (2D DXF) are drawn in a contrasting colour (`Viewport::renderScene`, `linesOnly`);
  so are the 2D lines of a DXF that also has 3D faces (parts without triangles, `EdgeSet::LinesOnly`), also with edges off; DXF
  LWPOLYLINE/POLYLINE bulges and the extrusion direction of ARC/CIRCLE/2D polylines are handled (`expandBulges`, `makeOcs` in
  `ExtraFormats.cpp`); `build_all.bat` empties `build\package` before staging; the point under the cursor is looked up once per
  wheel burst; zip sizes are sanity-checked; shader failures show a message (`Viewport::graphicsFailed`); GL buffers use 64-bit
  sizes; opening a file while another loads says so in the status bar.
- Features added in 0.4.0 (user request):
  1. Arrow keys keep the camera: `browseFolder` sets `keepCameraNext_`; `openFile` hands it to the load
     (`loadKeepsCamera_`) and `onLoaded` calls `Viewport::setModel(model, keepView, keepCamera)`, which keeps orientation,
     target and distance instead of the isometric fit (only once a model was shown). Unlike `keepView` (reload), hidden /
     transparent / selected parts are not carried over. Settings > General "Keep view" (`browse/keepCamera`, default on).
  2. Rotate (roll) the view: Ctrl + left drag (`Controls::roll`, 4th editable row "Rotate view (roll)" in Settings >
     Controls, saved as `controls/roll_button` / `roll_modifier`). `Drag::Roll` in `Viewport::mouseMoveEvent` turns the camera
     about its line of sight through `target_` by the angle the cursor moved around the centre of the view (like a dial),
     ignoring moves within 8 px of the centre. The user uses the classic layout (left = orbit), so Ctrl+left is free.
  3. Background parts (a list since 0.5.0): Settings > Background Part has the list (a row per part: path, folder button =
     choose another file, minus = remove; "Add Part..." adds one or more), a shared opacity 5-100 % and a shared "show" switch.
     Since 0.9.0 (user request) each row has a second line: "Own opacity" (checkbox + slider 5-100 %, used instead of the
     shared one) and "Show edges" (edges of that part on/off; they annoyed the user because they do not fade with the opacity
     and show through see-through parts). QSettings array `background/parts` (`path`, `ownOpacity`, `opacity`, `edges`, `visible`, `group`;
     `loadBackgroundParts` / `saveBackgroundParts` in `BackgroundParts.h`, which move the older `background/paths` list
     (0.5-0.8) and single `background/path` (0.4) into it), `background/opacity` (shared, percent, default 40),
     `background/visible`. `Viewport::BackgroundShape` / `RefMesh` carry the per-part opacity (-1 = shared) and edge switch. Key B shows/hides all
     (`toggleBackground`); the file name menu has "Add as Background Part" (not for models inside a zip). `MainWindow::
     loadBackgrounds` compares the list with `refModels_` (loaded, by path) and `refJobs_` (being read; a newer job id per path
     wins) and starts one thread per new part (`startBackgroundLoad`); a mesh quality change reads all again (`refQuality_`).
     Background parts are ALWAYS cached (user request: load as fast as possible): `ModelCache::loadBackground` /
     `storeBackground` use their own folder `...\cache\background` with no minimum load time, no size limit, also when the cache
     is switched off; `keepBackgrounds` deletes entries of parts no longer listed (or outdated files / incompatible cache generations). Clear in Settings > Cache clears them too. Cached models (open
     file and background parts) are read without the read lock, so they load in parallel; only real file reads go one after
     the other (`lockReading`, a mutex in `MainWindow.cpp`, because the CAD readers keep global settings); cache saves share
     one mutex (`g_saving`). `Viewport::setBackgroundModels` keeps one `RefMesh` (own GPU buffers) per model and reuses the
     ones already uploaded. Parts at 100 % are drawn like solid parts (and block clicks to parts behind them); parts below 100 % are
     drawn as "glass" (see below), edges at the part's own opacity (1.5x before 0.9.0). Selectable since 0.16.0 (see Parts tree), and their
     surfaces count for the orbit pivot and wheel zoom (`pickPoint` without part). Clip planes and the zoom limits use the
     sphere around the open model and all background parts (`sceneSphere`); Fit only fits the open model (the background
     parts when nothing is open). Drawn in their files' own coordinates (no offset). Included in snapshots. Background files
     are not watched: a changed file is read again at the next start (or when re-added).
- Windows integration (0.5.0, `src/WindowsIntegration.*`, called 1.5 s after start and when Settings are saved): the app is
  portable (a zip, no installer), so at every start it writes, for the current user only and pointing at the running exe:
  1. "View with CADscout" in Explorer's right-click menu for every type in `Formats.h` (`HKCU\Software\Classes\
     SystemFileAssociations\.<ext>\shell\CADscout`, single file only; Settings > General "Right-click menu",
     `windows/explorerMenu`, default on, off removes the keys). On Windows 11 it is under "Show more options": the compact menu
     needs a packaged app (the removed MSIX had an `IExplorerCommand` DLL for that).
  2. A Start menu shortcut `CADscout.lnk` (`FOLDERID_Programs`), which Windows search lists as an app (Settings > General
     "Start menu", `windows/startMenu`, default on, off deletes it). Rewritten only when it points elsewhere.
  3. Always: `HKCU\Software\Classes\Applications\CADscout.exe` (FriendlyAppName "CADscout", icon, open command,
     SupportedTypes), so "Open with" shows the proper name and a type set to "always open with" keeps working after the folder
     moved. Never removed (removing it would break the user's file type choices).
  4. Old entries: an "Open with" choice made for another copy of CADscout.exe (0.4, or before the folder moved) leaves a
     ProgId such as `stp_auto_file` pointing at the old exe; it showed as a second, broken "CADscout" in "Open with".
     `repointOldEntries` points such ProgIds (found through `.ext` default and both `OpenWithProgids` lists) at this exe and
     removes them from the `OpenWithProgids` lists. The cause was not confirmed on the user's PC (guess from the symptom).
  Values are only written when different; `SHChangeNotify(SHCNE_ASSOCCHANGED)` after a change. Right-click entry and Start
  menu confirmed working by the user (0.5.0).
- Uninstall (0.5.0, Settings > General "Uninstall CADscout...", confirmation box): `MainWindow::uninstall` cancels and waits
  for all loads, then `WindowsIntegration::uninstall` removes the right-click entry, Start menu shortcut, `Applications\
  CADscout.exe`, our ProgIds, `UserChoice` entries that point at them, `OpenWithList` entries, the settings key
  (`HKCU\Software\CADscout\CADscout`, then `CADscout` if empty), `%LOCALAPPDATA%\CADscout\CADscout` (cache) and
  `%TEMP%\CADscout`, and starts a hidden PowerShell script (`%TEMP%\CADscout-uninstall-<pid>.ps1`, deletes itself) that waits
  until no process runs from the program folder (max 2 min), deletes exactly the files in `CADscout-files.txt`, then
  empty folders. That list is written by the last `install(CODE ...)` rule in `CMakeLists.txt` (keep it last); without it
  (unpackaged build) the folder is left and the user is told to delete it. The app then quits without saving anything
  (`uninstalling_`; late load results are ignored). Not tested on a real PC yet.
- See-through drawing ("glass", 0.9.2, user request: a see-through part showed all its own edges and every edge behind it
  undimmed, which looked unnatural): background parts below 100 % and the open model's "Make Transparent" parts (25 %) are
  drawn last in `renderScene`, sorted farthest first by the view depth of the nearest corner of their box (background: model
  bounds; parts: `partBox`, worked out once per part; the middle was used in 0.9.2 and flipped the order of a mould around
  a body when the view turned a little). 0.9.4: with 2+ see-through parts each is drawn into its own picture (layers,
  up to 7; with more, neighbours in the sorted order share one): `glassScratch_` (multisampled like the view, starts with
  the solid parts' depth) is resolved by blit into `GlassLayer` (RGBA8 premultiplied colour + D24S8 depth texture, its front
  skin), and `kGlassFrag` combines them per pixel, sorted by depth, farthest first (correct for parts inside each other,
  e.g. a body sticking out of a see-through mould; per-part order flipped while orbiting in 0.9.3). 0.9.5 speed-ups (the user
  found 0.9.4 slow with 4+ see-through background parts on integrated graphics): a part alone in its picture is drawn in one
  pass (`drawItem(..., singlePass)`: depth write + "replace" blending, the nearest surface's colour wins) instead of a depth
  pass plus a colour pass, and the depth copy, clear, resolve and the combining are limited to the part's projected box
  (`screenRect`, scissor; `uRect` in the shader treats the rest of a picture as empty). Not measured on the user's PC. If that fails (no
  shader, FBO incomplete, GL error) `glassLayersFailed_` switches to the per-part order in the view, with the solid depth
  copied to `glassDepth_` and blitted back after each part (0.9.3). One see-through part is drawn straight into the view.
  Each one: 1) writes only the depth of its front skin (colour mask off),
  2) blends its colour where the depth equals that skin (so back/inner faces are left out), 3) draws its edges depth-tested
  against that skin (back edges vanish; open-model transparent parts' edges at 75 %). So everything behind it, edges
  included, is tinted by it. `drawEdges` skips transparent parts with surfaces. Print plates are drawn before the glass.
  Limit: the inside of a see-through part itself is no longer visible through its front wall. Checked here with a Linux test
  build under Xvfb (boxes), not yet by the user.
- Edge lines on the back of a solid (0.15.2; user: a short dash on the front of a thin wing, more so when zoomed out; it was an
  edge of the wing's rear side). The depth test cannot keep them apart: `glPolygonOffset` pushes sloping surfaces back by more
  than the wing's thickness when a pixel covers a millimetre. `computeEdgeFacing` (`src/EdgeFacing.*`, end of `loadModelFile`)
  stores for each edge line the directions of its two triangles (`Model::edgeFacing`, 8 bytes per point, in the cache), only for
  closed, outward-facing pieces of a part; zeros = unknown = always drawn. The line shader drops lines whose triangles both face
  away (`Viewport::skipBackEdges`; off for see-through parts while a section is on, their inside shows). Balanced meshing also went
  from 1e-3 to 3e-4 of the model's size (about 20-30 % more triangles), because the two sides of the wing crossed each other.
  Checked by comparing drawn line pixels with calculated visibility in 20 views: wing 1348 -> 17 wrong pixels, a housing 156 -> 66,
  no visible line lost. A front-facing edge close behind another thin surface can still show through when zoomed far out.
- Section view (0.10.0, user request): scissors button (`sectionBtn_`, Tabler "cut" icon, checkable = on/off) in the
  bottom-right corner. 0.11.0 (user request: the settings should not stay open): switching it on opens the card above it;
  choosing X / Y / Z closes it again (then the Up/Down keys move the plane), as do a click in the view and Esc
  (`showSectionCard`; Flip, slider and Step keep it open). While the section is on, a second button left of the scissors
  (`sectionSettingsBtn_`, Tabler "adjustments-horizontal") opens/closes the card. Card (`buildSectionCard`): X / Y / Z, Flip, slider + number box (0.1 mm), Step (default 20, `section/step`;
  axis and flip are remembered too, `section/axis`, `section/flip`; on/off and the position are not). Up/Down keys
  (`stepSection`): from a position between steps they snap to the next whole step (15 -> 20 up, 0 down), then move by one
  step. The range is the open model's box along the axis (background parts when nothing is open), widened to whole steps;
  a new file keeps the plane's position (to compare versions), a new axis starts in the model's middle. Drawing
  (`Viewport::setSection`): every vertex shader writes `gl_ClipDistance[0]` against `uClipPlane` (set by `setClipUniforms`;
  (0,0,0,1) = not cut; plates are never cut; picking is cut too); without Flip the side with larger coordinates is removed.
  Cut faces: since 0.14.1 worked out on the processor (`src/SectionFill.*`): per part, the triangles are cut with the plane, the
  outline is snapped to a fine grid, small gaps are closed (`OutlineCloser`, see 0.15.1 below), loose ends (sheets) dropped, and the inside (even-odd)
  split into trapezoids. `Viewport::rebuildCaps` does this only when the plane, the model or the shown solid parts change
  (`CapKey`; 4 M triangles: ~25 ms) and `drawSectionCaps` draws the pieces at 82 % of the part's most used colour, widened by
  0.05 pixel against gaps. Overlaps: drawn last to first without storing depth (depth differences and polygon offsets are too
  imprecise for thin pieces: they left slivers), then all depths; model parts win over opaque background parts.
  Before, the graphics card counted the surfaces behind each pixel (stencil invert). On the user's integrated Intel graphics that
  gave specks: single triangles miscounted, cut off at screen tiles (straight edges 320 px apart in a screenshot). Do not go back
  to it. The Intel fault itself cannot be reproduced here; the new faces match the old ones in 48 test views.
  See-through parts are cut but not filled. No outline along the cut.
  0.15.1 (user screenshot: jagged fills between the louvres of a car's floor): any two open ends within 2 % of the part's size
  were joined, which is 40-60 mm on a car-sized part. Now: gaps up to 0.05 % always; up to 2 % only when both ends point at each
  other (60 degrees); an outline whose two ends are within 1 % of its own length; the rest is dropped, and inner walls (3
  pieces meeting at a point) are taken out. The car's own file was not available (only a wing, which was fine), so the cause was
  worked out from the screenshots and rebuilt with a made-up louvred floor.
- Probe (0.11.0, user request, "like STAR-CCM+"): the "." key (`MainWindow::probeAtCursor`) shows the X / Y / Z of the
  surface point under the mouse in the click card (`popup_`) and the status bar, in the file's unit (2 decimals; inches with
  3 when Settings shows inches), and `Viewport::probe` marks the point with a blue dot (`probeShown_`, cleared by a mouse press,
  Esc or opening a file). It uses `pickPoint`, so hidden and see-through parts are skipped and opaque background parts count.
  The depth pass of `pickPoint` also draws the section's filled cut faces, so probe, orbit pivot and wheel zoom hit the cut face
  (checked with the Linux test build: Z = 20.00 on a cut at Z = 20).
  0.11.1 (user: probing a flat face from a slanted view gave different values): the depth was read at one device pixel but
  turned back into a point at the cursor's (logical) pixel centre, half a pixel apart at display scales like 125 % / 150 %.
  Now the mesh shader also writes the surface point itself (`fragPos`, location 1) and `pickPoint`'s depth pass stores it in a
  second, RGBA32F picture of `pickFbo_` (draw buffers 0+1 only in that pass); the depth is the fallback. Test build: a flat face
  at Z = 80 read 79.81-79.97 before and exactly 80.00 after at scale 1.25 and 1.5.
- Parts tree (0.16.0, user request; `src/PartsTree.*`, wired in `MainWindow::setupTree`): at the left, opened / closed with
  the tab next to it or T (`tree/visible`, `tree/width`). Since 0.17.0 (user request: block less of the screen) it is a child of the
  viewport and floats over it without a background, only as tall as its rows (`layoutTree`, `contentHeight`), width by dragging
  `WidthGrip`; text and icons have a soft rim in the window colour to stay readable on the model. Its own `palette()` has a
  transparent (black) Window colour because of the style sheet: use `QApplication::palette()`. Top: the open file with `Model::nodes` (an only part or a top assembly
  named like the file has no row of its own). Below: "Background Parts" with groups, parts and the parts inside each file.
  The widget only reports (`selectionEdited`, `partsVisibility`, `backgroundVisibility`, ...); MainWindow changes the view / settings
  and gives the state back (`setPartStates`, `setBackground`). Rows are drawn by `drawRow` itself (same look in every Windows
  style). It takes no keyboard focus, so the arrow keys keep browsing / moving the section plane. Folding is remembered by row
  name while the program runs.
  Selection: several parts can be highlighted (`Viewport::setSelection`, `highlight_`; `selected_` only when it is exactly one);
  background parts and parts inside them too (`RefMesh::lit`, `litParts`). In the view a click reaches a background part only where
  the open model is not hit (`pickPoint(..., ref)`), a second click on it takes the highlight away; Ctrl + click adds.
  Groups: `BackgroundPart::group` (a name; same name = same group) and `visible` (own eye) in `background/parts`. A group acts as
  one for selecting, the eye, opacity, edges and removing, but its parts stay separate files and see-through bodies. Parts inside a
  background file have no eye of their own (only the whole file). Hidden background parts are left out of
  `setBackgroundModels` (their graphics card copy is freed) but stay loaded.
  Checked with the whole window built on Linux with a stand-in file reader (light and dark theme, 20,000 parts: ~30 ms).
- "Drop a 3D model here" (`hint_`, `MainWindow::updateHint`) only shows on an empty view: not while loading and not while
  background parts are shown.
