# Sona Activity SDK

A plugin is an **activity**: a folder of QML/JavaScript hosted by the server and run by each
participant's client. The API is **experimental**. Full references: `sdk/README.md` and
`sdk/API.md`.

```
my-activity/
  activity.conf     name, description, icon, limits
  main.qml          entry point (root: Item)
```

1. Create a folder with the two files above (the whiteboard in `server/activities/cizim/` is a working
   example).
2. In Sona open the activities menu and choose the folder option to run it locally without a server.
3. Check it: `python tools/activity_lint.py path/to/my-activity`
4. Install: `sudo sona-admin install-activity my-activity.zip`

**Trust model:** activities run inside the Sona process with your user's privileges. The import and
network restrictions are **not a real sandbox**. A malicious activity can, for example, write image
files, read the clipboard or freeze the application. Install only code you have read or whose author
you trust. Packages are not signed.

The built-in activity, a shared whiteboard, is served by the server and is currently available in
Turkish only.

## Next steps

- `server/activities/cizim/` shows a live event stream and sending history to late joiners.
- Test with two clients against a real server; the mock server has no activity support.
- Report SDK problems with the *Plugin SDK issue* template.
