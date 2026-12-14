# Windows client

- **Sidebar**: rooms with the people in them, and the list of online users.
- **Chat**: messages, files (drag and drop), link previews and read receipts.
- **Direct messages**: open a user's card or double-click the user.
- **Quick switcher**: `Ctrl+K` finds rooms, people and commands.
- **Tray**: closing the window can keep Sona running in the system tray; the tray menu has mute,
  deafen, leave voice room, do not disturb and quit.
- **Settings**: appearance and language, audio devices and filters, streaming quality,
  notifications and sounds, files.

Link previews contact the linked site from your computer, so that site can see your IP address. They
can be turned off in Settings.

## Building the client

Visual Studio with the C++ desktop workload, Qt 6.8.3 (MSVC x64) and vcpkg are required:

```powershell
.\scripts\build-windows.ps1
```

The portable folder and zip are written below the build directory. See `docs/BUILD_AND_TEST.md`.
