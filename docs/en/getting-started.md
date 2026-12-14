# Getting started

You need the Sona client, a [connection file](connection-files.md) (or the address of a server) and
the server password.

1. Extract the Sona package to any folder and run `Sona.exe`. No installer is required.
2. Open the `.sona` file (**Bağlantı dosyası aç**) or drag it onto the connect screen. Without a
   file, enter the server address (add `:port` only if it is not 7777). Then enter the server password.
3. On the first connection the server asks for a user name.
4. Without a connection file, a server with a self-signed certificate needs its fingerprint
   (or an invite link of the form `sona://sona.example.com:7777#fp=<64 hex characters>`).
   Enter it under the advanced options. Sona does not connect to a server it cannot verify.
5. Click a room to join it.

The interface language follows the system language (English or Turkish). You can change it at any
time in **Settings > General > Dil / Language**, without reconnecting. Installations that were used
before language selection existed stay in Turkish until you change the setting.
