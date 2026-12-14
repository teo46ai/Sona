# Overview

- **Rooms** combine text chat and voice. There are also direct messages between users.
- **Screen sharing**: share a screen or a window, watch several streams at once.
- **File sharing** with pause and resume.
- **Activities**: small shared applications (QML/JavaScript) hosted by the server, such as a shared
  drawing board (presentation review is an optional server feature).
- **Admin panel** for server owners and moderators.

The client is written in C++20 with Qt 6 Quick. The server is a single-threaded C++ program that
relays voice and video between participants. Control traffic uses TLS 1.3; voice and video packets
use AES-256-GCM over UDP. The default port is 7777 (TCP and UDP).

**This is not end-to-end encryption.** The server decrypts and can see everything that passes through
it. Use a server run by someone you trust. See [Known limitations](known-limitations.md).
