#!/usr/bin/env python3
"""Synthetic server data directory generator (file based Storage format). USES NO REAL DATA.

Use: python3 tools/storage_gen.py <output_dir> <küçük|orta|büyük | k,r,m> [--seed N] [--hot 0.4] [--dm 0.2]

Produced: channels.txt, accounts.tsv, profiles.tsv, reads.tsv, history/<ch>.log, dm/<hexA>__<hexB>.log,
manifest.json (for comparison and benchmark: hot room, heavy user, record counts).
Message line (v2): id \t uid \t ts \t name \t recipient \t fileId \t size \t fileName \t text
The same seed produces the same bytes (reproducible).
"""
import hashlib
import json
import os
import random
import sys

SETS = {"küçük": (25, 10, 10_000), "kucuk": (25, 10, 10_000),
        "orta": (100, 25, 100_000),
        "büyük": (1000, 100, 1_000_000), "buyuk": (1000, 100, 1_000_000)}

WORDS = ["merhaba", "selam", "nasılsın", "bugün", "toplantı", "şimdi", "yarın", "çok", "güzel", "öğle", "yemeği",
         "ışık", "ağaç", "çalışıyor", "gönder", "dosyayı", "yayın", "başlıyor", "ses", "gelmiyor", "tamam", "olur",
         "İstanbul", "Çanakkale", "ÖĞÜŞİÇĞ", "şğüıöç", "👍", "😀", "🎉", "🔥", "\\o/", "lol", "bak", "şuna"]


def hexs(s): return s.encode().hex()


def text(rng):
    n = rng.choice((2, 4, 8, 16, 30, 60))
    t = " ".join(rng.choice(WORDS) for _ in range(n))
    r = rng.random()
    if r < 0.03: t += "\\ntam satır sonu"          # multi line (escaped \n)
    elif r < 0.05: t += "\\tsekme"                  # escaped tab
    elif r < 0.06: t += " yol C:\\\\dizin\\\\dosya"   # escaped backslash
    return t[:400]


def main():
    out, spec = sys.argv[1], sys.argv[2]
    seed, hot, dmShare = 1, 0.4, 0.2
    a = sys.argv[3:]
    for i, v in enumerate(a):
        if v == "--seed": seed = int(a[i + 1])
        if v == "--hot": hot = float(a[i + 1])
        if v == "--dm": dmShare = float(a[i + 1])
    if spec in SETS: nu, nr, nm = SETS[spec]
    else: nu, nr, nm = (int(x) for x in spec.split(","))
    rng = random.Random(seed)
    os.makedirs(out + "/history", exist_ok=True)
    os.makedirs(out + "/dm", exist_ok=True)
    os.makedirs(out + "/profiles", exist_ok=True)
    os.makedirs(out + "/files", exist_ok=True)
    os.makedirs(out + "/uploads", exist_ok=True)

    names = ["Kullanici%04d" % i for i in range(nu)]
    lnames = [n.lower() for n in names]
    base_ts = 1_700_000_000_000

    with open(out + "/channels.txt", "w", encoding="utf-8", newline="\n") as f:
        for c in range(1, nr + 1): f.write("%d\toda%d\n" % (c, c))
    with open(out + "/accounts.tsv", "w", encoding="utf-8", newline="\n") as f:
        for i, l in enumerate(lnames):
            dh = hashlib.sha256(("dev%d-%d" % (seed, i)).encode()).hexdigest()
            f.write("%s\t%d\t%s\t%s\t%d\t%d\n" % (l, i + 1, names[i], dh, base_ts, base_ts + 1000 * i))
    with open(out + "/profiles.tsv", "w", encoding="utf-8", newline="\n") as f:
        for i, l in enumerate(lnames): f.write("%s\t%s\tpreset:%d\tpreset:%d\n" % (l, names[i], i % 8, i % 5))

    # DM pairs: each user ~8 peers; the heavy user (0) many peers
    pairs = set()
    for i in range(nu):
        for _ in range(8 if i else min(nu - 1, 40)):
            j = rng.randrange(nu)
            if j != i: pairs.add((min(i, j), max(i, j)))
    pairs = sorted(pairs)   # index order = name order (zero padded names): matches the file name lower/upper rule

    hot_room = 1
    bufs, counts = {}, {}
    deleted = {}
    maxid = {}
    for mid in range(1, nm + 1):
        ts = base_ts + mid * 1000 + rng.randrange(1000)
        r = rng.random()
        if r < dmShare:
            # DM: share of the hot pair (0,pairs[0]) high
            pr = pairs[0] if rng.random() < 0.3 else rng.choice(pairs)
            if rng.random() < 0.5: s, t = pr
            else: t, s = pr
            key = ("dm", pr)
        else:
            ch = hot_room if rng.random() < hot else rng.randrange(1, nr + 1)
            s, t = rng.randrange(nu), -1
            key = ("ch", ch)
        fid = fsz = 0; fname = ""
        if rng.random() < 0.02:
            fid, fsz, fname = 1_000_000_000 + mid, rng.randrange(1000, 5_000_000), "dosya%d.png" % mid
        line = "%d\t%d\t%d\t%s\t%s\t%d\t%d\t%s\t%s\n" % (mid, s + 1, ts, names[s], names[t] if t >= 0 else "", fid, fsz, fname, text(rng))
        bufs.setdefault(key, []).append(line)
        counts[key] = counts.get(key, 0) + 1
        maxid[key] = mid
        if rng.random() < 0.01:
            deleted.setdefault(key, []).append(mid)

    for key, lines in bufs.items():
        if key[0] == "ch": path = "%s/history/%d.log" % (out, key[1])
        else: path = "%s/dm/%s__%s.log" % (out, hexs(lnames[key[1][0]]), hexs(lnames[key[1][1]]))
        with open(path, "w", encoding="utf-8", newline="\n") as f:
            f.writelines(lines)
            for d in deleted.get(key, []): f.write("#DEL\t%d\n" % d)

    # read marks: each user in a few conversations
    with open(out + "/reads.tsv", "w", encoding="utf-8", newline="\n") as f:
        for i, l in enumerate(lnames):
            for ch in rng.sample(range(1, nr + 1), min(nr, 5)):
                f.write("c:%d\t%s\t%d\n" % (ch, l, rng.randrange(1, nm)))

    hot_dm = max((k for k in counts if k[0] == "dm"), key=lambda k: counts[k], default=None)
    man = {"users": nu, "rooms": nr, "messages": nm, "seed": seed, "hot_room": hot_room,
           "hot_room_count": counts.get(("ch", hot_room), 0),
           "hot_dm": [names[hot_dm[1][0]], names[hot_dm[1][1]]] if hot_dm else None,
           "hot_dm_count": counts.get(hot_dm, 0) if hot_dm else 0,
           "heavy_user": names[0], "deleted_total": sum(len(v) for v in deleted.values()),
           "dm_files": sum(1 for k in counts if k[0] == "dm")}
    with open(out + "/manifest.json", "w") as f: json.dump(man, f, ensure_ascii=False, indent=1)
    print(json.dumps(man, ensure_ascii=False))


if __name__ == "__main__":
    main()
