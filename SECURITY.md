# Security policy

Türkçe özet aşağıdadır.

## Reporting a vulnerability

**Do not open a public issue for a security problem.** Use GitHub's private vulnerability reporting
(repository **Security** tab → [**Report a vulnerability**](https://github.com/teo46ai/Sona/security/advisories/new)).

> Maintainer note: this feature must be enabled in the repository settings when the repository is made
> public. Until then use the e-mail address below.

Include the version, platform, steps to reproduce and the impact. Remove passwords, keys, tokens, real
server addresses and other people's data from logs.

You can also report privately by e-mail to **sona.opensource@gmail.com**.

There is no bug bounty and no guaranteed response time. This is a small project.

## Supported versions

Only the newest release receives fixes. There is no public release yet.

## Known limits (not vulnerabilities by themselves)

- No end-to-end encryption: the server operator can see all content. Data at rest is not encrypted.
- Activities are not sandboxed; installing an untrusted activity means running untrusted code.
- Linux stores the saved password with obfuscation only.
- Update signing keys cannot be revoked remotely.
- No independent professional audit has been done.

Details (Turkish): [`docs/SECURITY.md`](docs/SECURITY.md), [`docs/THREAT_MODEL.md`](docs/THREAT_MODEL.md),
[`docs/UPDATER_SECURITY_REVIEW.md`](docs/UPDATER_SECURITY_REVIEW.md).

## Türkçe özet

Güvenlik sorunları için **herkese açık issue açmayın**; deponun **Security → Report a vulnerability**
bölümünü kullanın (public depo açıldığında ayarlardan etkinleştirilmelidir) ya da
**sona.opensource@gmail.com** adresine yazın. Loglardan parola, anahtar,
token, gerçek sunucu adresi ve başkalarının verilerini temizleyin. Ödül programı ve garantili yanıt
süresi yoktur.
