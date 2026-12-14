# Configuration

File: `/etc/telsiz/server.conf` (example: `server/server.conf.example`). Restart the service after
editing it by hand: `sudo systemctl restart telsiz`.

| Key | Meaning |
|---|---|
| `server_name` | Name shown in the client |
| `port` | TCP and UDP port (default 7777) |
| `bind` | Listen address; empty means all interfaces |
| `password` | Shared password required to connect. **Empty means anyone can connect** |
| `tls_cert`, `tls_key` | Certificate chain and key; default `tls.crt` / `tls.key` next to the file |
| `rekey_seconds` | Media key rotation interval |
| `channels` | Rooms created on first start |
| `max_users`, `max_channels` | Limits |
| `allow_channel_edit` | Whether users may create and delete rooms |
| `history_size` | Messages kept in memory per room (all history stays on disk) |
| `file_quota_mb`, `max_file_mb` | Total file storage and single file limit; oldest files are deleted when full |
| `data_dir` | Persistent data folder |
| `activities_allow` | Activities offered to users (default `cizim`, the whiteboard; `*` = all installed) |
| `convert_sandbox`, `convert_timeout`, `convert_mem_mb` | Isolation and limits of the optional presentation conversion |

Many settings can also be changed in the admin panel. If `server.conf` is not writable by the
service, the panel writes `panel.conf` in the data folder, which is read after `server.conf`.
