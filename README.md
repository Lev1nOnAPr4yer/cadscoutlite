# CADscout

**CAD & 3D print file viewer for Windows.** Open a model, look around, see what is in it. No CAD program needed.

A small, fast window for a quick look at a model.

## Download

Every push to `main` is built on GitHub (`.github/workflows/build.yml`). Download the zip from
[Releases](../../releases) ("Latest build"), or from the **Artifacts** of the newest run in the Actions tab, unpack it
anywhere and run `CADscout.exe` (no installer; the zip holds every DLL it needs).

### Upgrading from the previous edition

Close the old viewer. Unpack the entire new folder separately and run `CADscout.exe` once **before**
uninstalling the old version. An empty profile imports your settings, including background parts and
their opacity. Check them and close the new viewer. Now you can uninstall the old copy from its own
Settings > General, then reopen CADscout to restore the Explorer menu. Windows may ask you to choose
the new executable as your default viewer. The model cache rebuilds automatically.

Keep the two folders separate. The old uninstaller deletes the DLLs listed in its own folder.
Under Program Files, Windows may require administrator approval to remove leftover files.

## What CADscout does

- **Look around:** left drag orbits, right drag pans, middle drag or the wheel zooms (changeable in Settings), Ctrl + left
  drag rotates the view around the screen centre, a view cube for standard views, fit, parallel view (perspective in
  Settings), light and dark theme.
- **Section view:** the scissors button in the bottom-right corner cuts the model across X, Y or Z (the settings card closes
  once an axis is chosen; the button next to the scissors opens it again); the Up/Down arrow keys or the slider move the
  plane (in whole steps, 20 mm by default), Flip keeps the other side, and cut solids show a filled face.
- **Probe:** press "." to see the X / Y / Z coordinates of the point under the mouse.
- **Compare versions:** the Left/Right arrow keys keep the camera angle when they open the next file, and
  **background parts** (a list in Settings > Background Part, or "Add as Background Part" in the file name menu) stay in
  the view whatever file is open, at a shared opacity or one per part, with or without their edge lines; the B key
  shows or hides them. They are always kept in the
  cache, so they appear quickly at every start. On large displays with at least three transparent
  backgrounds, the view temporarily uses fewer pixels during navigation. It sharpens when motion stops.
  Snapshots keep full quality.
- **Feels installed:** "View with CADscout" in Explorer's right-click menu (on Windows 11 under "Show more options"), a
  Start menu entry that Windows search finds, and the proper name in "Open with" (each can be switched off in
  Settings > General). Settings > General > Uninstall removes the program and everything it saved.
- **Fast:** STEP files are repaired on all processor cores, and models that took a while to load are kept in a cache,
  so opening them again is almost instant.
- **Parts:** click a part to see its name and size; right-click to hide it, show only it or make it transparent.
- **Sizes:** the model's size (W × D × H) in the status bar, in mm or inches.
- **Snapshot:** Ctrl+C copies the view as a sharp picture with a transparent background.
- **Follows your work:** the file reloads by itself when it is saved again (F5 to reload by hand), keeping the camera
  and the hidden or transparent parts.
- **Browse:** Left and Right open the previous or next model in the folder. For local STEP files up to
  64 MiB, CADscout can prepare one file ahead and keep the previous model in memory. Turning off arrow-key
  browsing in Settings > General also turns off preloading. You can also use recent files, open a second
  window (Ctrl+N), or drag and drop a file.
- **3D printing projects:** for 3MF files a side panel (key I) shows the printer, print profile, filaments, plates,
  objects and the slicing result.

## What it opens

| Format | Extensions |
|---|---|
| STEP | `.stp` `.step` |
| IGES | `.igs` `.iges` |
| BREP | `.brep` |
| STL | `.stl` |
| OBJ (with `.mtl` colours) | `.obj` |
| PLY | `.ply` |
| VRML | `.wrl` `.vrml` |
| glTF | `.gltf` `.glb` |
| 3MF, including Bambu Studio / Orca Slicer projects | `.3mf` |
| DXF (ASCII; 3D faces and 2D lines) | `.dxf` |

CADscout also opens these files inside a `.zip` archive without unpacking it first (it asks which one when the zip
holds several).

For Bambu Studio / Orca Slicer projects it shows every plate with its printer bed, the objects and parts with their
filament colours, and a click on a plate or part shows the plate name and print time, or the object and its filament.

SolidWorks files (`.sldprt`, `.sldasm`) use a closed format that cannot be read directly: export them to STEP first.

## Build

Windows, Visual Studio 2022 (C++), CMake 3.21+, and [vcpkg](https://github.com/microsoft/vcpkg) (Qt 6 and OpenCASCADE are
installed from `vcpkg.json`; the first build compiles OpenCASCADE and takes a while).

```
cmake -S . -B build -DCMAKE_TOOLCHAIN_FILE=C:/vcpkg/scripts/buildsystems/vcpkg.cmake
build_all.bat
```

`build_all.bat` builds CADscout and stages it with all its DLLs in `build\package\CADscout`.

The version number lives only in `vcpkg.json` (`version-string`). Test models are in `samples/`.

## License

CADscout is free software under the [MIT license](LICENSE).

It is built with [Qt](https://www.qt.io/) (LGPL v3), [Open CASCADE Technology](https://dev.opencascade.org/)
(LGPL 2.1 with the Open CASCADE exception) and other open-source libraries (zlib, RapidJSON, Tabler Icons, ...).
Their licenses are listed in [THIRD-PARTY-NOTICES.txt](THIRD-PARTY-NOTICES.txt), which is also shown in the app
(About window, button in the toolbar or F1) and shipped next to the programs.

## Support

CADscout is free, and nothing is unlocked by paying. If it is useful to you, you can support its development with a
donation on [Buy Me a Coffee](https://www.buymeacoffee.com/luismatias) or [Ko-fi](https://ko-fi.com/oluismatias).

## Status

Early version: CADscout has not been tested with many files yet.
