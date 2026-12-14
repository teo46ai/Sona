# Connection files (`.sona`)

A connection file tells the Sona client where a server is and how to check its identity. The server
owner creates it once and sends it to the users.

It contains **no password, account name or private key**. Users still need the server access
password, and their own name on first sign-in.

## Creating one

`server/install.sh` writes one at the end of a new installation. To create it again:

```bash
sudo sona-admin export-connection [--address <host or IP>] [--out <directory>]
```

Without `--address` the public address entered during setup is used. Without `--out` the file goes
into the home directory of the user who ran `sudo`. Copy it to your own computer (for example with
`scp`) and share it.

## Opening one

On Windows:

- connect screen, **Bağlantı dosyası aç** (open connection file), or drag the file onto that screen;
- `Sona.exe path\to\server.sona`; if Sona is already running, the running window receives the file;
- double-click, after turning on **.sona dosyalarını Sona ile aç** in the settings. Sona never takes
  over the file type by itself.

Opening a file does not drop an active session without asking. If the file names a server you have
saved with a **different** certificate fingerprint, Sona warns before anything changes.

On Linux Sona registers no file type. To do it yourself, add a MIME type for `*.sona` and a desktop
entry that runs `sona-desktop %f`. This has not been tested.

## Trust model

| `trust` | Meaning |
|---|---|
| `pin` | Self-signed certificate. The client accepts only a certificate with exactly this fingerprint |
| `ca` | Publicly trusted certificate. The client verifies the chain and the host name |

A pinned file is only as trustworthy as the way you received it. Somebody who can replace the file
can point you to another server. Send it over a channel you trust, and compare the fingerprint
(`sudo sona-admin fingerprint`) if in doubt. A connection file can never turn certificate checking off.

If the server key changes, old files stop working. Create and share a new one. Renewing a
certificate with `sona-admin renew-certificate` keeps the key, so the fingerprint stays the same.

## Format (version 1)

UTF-8 JSON, one flat object, at most 4096 bytes.

```json
{
  "format": "sona-connection",
  "version": 1,
  "name": "Example server",
  "host": "sona.example.com",
  "port": 7777,
  "trust": "pin",
  "fingerprint": "0000000000000000000000000000000000000000000000000000000000000000"
}
```

| Field | Rule |
|---|---|
| `format` | `sona-connection` |
| `version` | `1` |
| `name` | Display name, at most 64 characters, no control or direction-override characters |
| `host` | IPv4, IPv6 (without brackets) or ASCII host name |
| `port` | 1 to 65535 |
| `trust` | `pin` or `ca` |
| `fingerprint` | 64 hexadecimal digits (SHA-256 of the certificate public key). Only with `pin` |

The client rejects unknown fields, repeated keys, missing fields and nested values. The example above
is synthetic and does not connect to anything.
