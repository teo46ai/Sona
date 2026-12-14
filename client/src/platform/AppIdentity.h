#pragma once
#include <string>

// Making Windows recognize the application as a "real application":
//  - AppUserModelID (taskbar grouping, application name in notifications, pinning)
//  - Start menu shortcut (All apps list, search, "Pin to Start")
// On other platforms the functions do nothing.
namespace platform {

// Call at the start of main(), before any window is created.
void setAppUserModelId();

// Creates the Start menu shortcut (Programs\Sona.lnk) / updates it if the exe moved (enable=true), or removes it.
// Runs on a background thread; does not delay startup.
void syncStartMenuShortcut(bool enable);
// Shortcut description (in the interface language); call before syncStartMenuShortcut.
void setShortcutDescription(const std::wstring& text);

// Creates a desktop shortcut (Settings > General). true on success.
bool createDesktopShortcut();

// Does this platform support shortcuts (Windows only)
bool shortcutsSupported();

// Start with Windows (HKCU\...\Run, value "Sona"; with the "--autostart" argument).
// enable=true refreshes the path on every call (if the exe moved). true on success.
bool setAutostart(bool enable);

// ".sona" files open with Sona (current user only, opt-in). Windows only.
bool fileAssociated();
// false: another program owns the extension (left untouched) or the registry could not be written
bool setFileAssociation(bool enable);
// Was the application started automatically by Windows (--autostart on the command line)
bool launchedByAutostart(int argc, char** argv);

} // namespace platform
