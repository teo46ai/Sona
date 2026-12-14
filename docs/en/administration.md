# Administration

Administrator accounts are separate from the server password. There is no default account. The installer
creates the first owner; add more on the server:

```bash
sudo sona-admin add-admin <name> owner      # the password is asked in the terminal
sudo sona-admin add-admin <name> moderator
sudo sona-admin list-admins
```

Sign in from the client with the admin panel. The session belongs to that connection only and ends
when you disconnect. The server checks the role for every action.

The panel covers: overview, users, rooms, roles, bans, messages, files, activities (including plugin
upload, owner only), server settings, performance and an audit log. It cannot run shell commands,
read other users' direct messages or download the TLS key.

Useful commands: `sona-admin status`, `logs`, `follow`, `restart`, `users`, `fingerprint`,
`renew-certificate`, `export-connection`, `activities`, `install-activity`, `remove-activity`. `sona-admin reset` deletes data;
read its confirmation text carefully.

Server messages that come from the server itself (for example rejection reasons and audit entries)
are currently shown in Turkish even when the client is in English.
