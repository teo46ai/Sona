# Server setup

The installation script targets Ubuntu. It needs OpenSSL 3.0 or newer. Compatibility with Ubuntu
22.04 has **not** been re-verified for the current release.

```bash
sudo bash server/install.sh
```

## What a new installation asks

| Question | Default |
|---|---|
| Server display name | `Sona` |
| Public IP address or host name | first public address of the machine |
| Server port (TCP and UDP) | `7777` |
| Server access password | generated if left empty |
| TLS certificate (public address only) | self-signed; Let's Encrypt is optional |
| Administrator username | `admin` |
| Administrator password (twice, at least 10 characters) | none |

The **server access password** lets somebody connect. The **administrator password** manages the
server from inside Sona. Use two different passwords. The administrator password is read without
echo and is never passed as a command line argument.

The script then compiles the server, creates the `telsiz` systemd service, creates a TLS key and
certificate if none exist, creates the owner account, adds `ufw` rules for the port and writes a
[connection file](connection-files.md). The internal service and folder names use the project code
name `telsiz`.

Send the connection file and the server access password to your users.

You can type your own access password, or leave it empty to have a random one generated. A generated
password is not written to the installer output or logs. At the end of an interactive installation
the script offers to show it once on your terminal (default: no). At any time, root can read it from
the configuration file, which only root and the server's service account can read:

```bash
sudo grep '^password' /etc/telsiz/server.conf
```

If you later change the password in the administrator panel inside Sona, the panel's setting
overrides `server.conf`, and this command shows the old value.

## Running it again

An existing configuration, TLS key, accounts, messages and activities are kept. Running the script
again updates the program. An existing owner account is never changed.

## Unattended installation

`--non-interactive` reads `SONA_SERVER_NAME`, `SONA_PUBLIC_ADDRESS`, `SONA_PORT`, `SONA_TLS_MODE`
(`self-signed`, `domain` or `ip`), `SONA_ACME_EMAIL`, `SONA_SERVER_PASSWORD_FILE` and
`SONA_ADMIN_PASSWORD_FILE`. Passwords are read from files, never from the environment itself.

## Small servers

The script picks the number of compile jobs from the available memory and container limits, and
switches to a low-memory compiler setting when memory is short. Override it with
`SONA_BUILD_JOBS=1`. In a 900 MiB memory limit under WSL the build finished with one job in about one
minute; this has **not** been measured on a real VPS. A slower processor needs much longer. If the
build is killed, add swap and run the script again.

## Certificates from a public CA

With a domain name or a public IP address:

```bash
sudo sona-admin get-certificate domain <name> [email]
sudo sona-admin get-certificate ip <address> [email]
```

Port 80/TCP must be reachable and free; the script does not stop a web server for you. A real
Let's Encrypt issuance has **not** been tested.

## Optional presentation activity

PowerPoint presentation review is not installed by default, so a server needs no LibreOffice. To
add it:

```bash
sudo SONA_ENABLE_PRESENTATION=1 bash server/install.sh
```

A server that already had it keeps the stored presentations, but conversion works only when the
server is built this way.

## Backup

Back up `/etc/telsiz` and `/var/lib/telsiz`. The data on the server is not encrypted at rest.
