#pragma once

// Makes the portable program feel installed, without an installer. Everything is written for the current Windows user only
// (no administrator rights) and points at the exe that is running, so moving the program folder and starting it once from
// the new place updates it.
namespace WindowsIntegration {

// explorerMenu: "View with CADscout" in Explorer's right-click menu of model files (Settings > General).
// startMenu: a "CADscout Lite" shortcut in the Start menu, which is also what Windows search finds (Settings > General).
// Always: the program's name, icon and command for Windows' "Open with" list, so a file type set to open with CADscout keeps
// working after the folder moved. Adds, updates or removes entries only where they differ from what is wanted.
void apply(bool explorerMenu, bool startMenu);

}  // namespace WindowsIntegration
