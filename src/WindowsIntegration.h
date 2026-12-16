#pragma once
#include <QString>

// Makes the portable program feel installed, without an installer. Everything is written for the current Windows user only
// (no administrator rights) and points at the exe that is running, so moving the program folder and starting it once from
// the new place updates it.
namespace WindowsIntegration {

// explorerMenu: "View with CADscout" in Explorer's right-click menu of model files (Settings > General).
// startMenu: a "CADscout" shortcut in the Start menu, which is also what Windows search finds (Settings > General).
// Always: the program's name, icon and command for Windows' "Open with" list, so a file type set to open with CADscout keeps
// working after the folder moved. Adds, updates or removes entries only where they differ from what is wanted.
// Also repoints file-type entries that Windows made for an older copy of CADscout.exe (an "Open with" choice made before
// 0.5.0 or before the folder moved) to this exe and drops them from the "Open with" list, so it shows CADscout only once.
void apply(bool explorerMenu, bool startMenu);

// Only predict files on local fixed drives that are already available offline.
bool localFile(const QString& path);

// Settings > General > Uninstall: removes everything CADscout put on the PC for this user (right-click entry, Start menu
// shortcut, "Open with" entries, settings, cache, temporary files) and starts a hidden helper that deletes the program's own
// files once every CADscout window from this folder has closed. Only the files listed in CADscout-files.txt (written
// at packaging) are deleted, then the folder if it is empty. Returns false when there is no such list (a build that was not
// packaged): then the program folder is left for the user to delete.
bool uninstall();
QString programFolder();  // folder of the running exe (native separators)

// The frameless main window has no Windows frame, so Windows did not snap it (drag to the top edge = maximize, to the
// left/right edge = half screen, Win+arrow keys). Adds the "resizable" frame style; Qt keeps the frame itself invisible.
void allowSnapping(quintptr windowHandle);

}  // namespace WindowsIntegration
