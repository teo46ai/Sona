#!/usr/bin/env python3
"""Iteration 21: interface language choice. Isolated profile, offscreen, null audio; no network connection.

  new install     ui/language = system; system language tr -> Türkçe, en -> English, unsupported (de) -> English
  old profile     no ui/language but other keys exist -> "tr" written once (experience unchanged)
  persistence     a saved en/tr preference is independent of the system language and kept across restarts

    python tests/i18n_language.py --exe C:/telsiz-build/client/Sona.exe
"""
import argparse, os, re, shutil, subprocess, sys, tempfile

LANGUAGES = ("tr en de fr es it pt_BR pt_PT nl ru uk pl cs ro sv el zh_CN zh_TW ja ko hi bn ur ar fa he id vi th az").split()
OLD_PROFILE = "[ui]\ngraphicsApi=software\ncloseToTray=false\nstartMenuShortcut=false\n"


def run(exe, profile, system_lang):
    """Starts the application, takes a screenshot and waits for it to close. Returns (active language, settings file)."""
    env = {k: v for k, v in os.environ.items() if not k.startswith("TELSIZ_")}
    shot = os.path.join(profile, "ekran.png")
    env.update(TELSIZ_PROFILE_DIR=profile, TELSIZ_MULTI="1", TELSIZ_NULL_AUDIO="1", QT_QPA_PLATFORM="offscreen",
               QT_QUICK_BACKEND="software", QT_FORCE_STDERR_LOGGING="1", TELSIZ_SYSTEM_LANG=system_lang,
               TELSIZ_SCREENSHOT=shot, TELSIZ_SCREENSHOT_DELAY="1200", TELSIZ_NO_CAPTURE="1",
               QT_QPA_FONTDIR=os.path.join(os.environ.get("WINDIR", "C:/Windows"), "Fonts"))
    r = subprocess.run([exe], env=env, capture_output=True, timeout=45)
    log = r.stderr.decode("utf-8", "replace") + r.stdout.decode("utf-8", "replace")
    found = re.findall(r"dili: ([a-z]{2}(?:_[A-Z]{2})?)\b", log)   # ASCII fragment independent of console encoding
    bad = [l for l in log.splitlines() if "yüklenemedi" in l or "qrc:" in l and ("Error" in l or "rror:" in l)]
    if bad:
        print("\n".join(bad[:5]))
        found = []
    with open(os.path.join(profile, "Telsiz", "Telsiz.ini"), encoding="utf-8", errors="replace") as f:
        ini = f.read()
    return (found[-1] if found else None), ini


def preference(ini):
    m = re.search(r"^language=(\w+)", ini, re.M)
    return m.group(1) if m else None


def main():
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    exe = argparse.ArgumentParser()
    exe.add_argument("--exe", required=True)
    exe = exe.parse_args().exe
    ok = True
    # (name, initial settings file, [(system language, expected language, expected preference)])
    cases = [
        ("yeni tr", None, [("tr-TR", "tr", "system")]),
        ("yeni en", None, [("en-US", "en", "system")]),
        ("yeni de", None, [("de-DE", "de", "system")]),
        ("yeni zh-Hant", None, [("zh-Hant-HK", "zh_TW", "system")]),
        ("yeni desteklenmeyen", None, [("sw-KE", "en", "system")]),
        ("eski profil", OLD_PROFILE, [("en-US", "tr", "tr"), ("en-US", "tr", "tr")]),
        ("kayitli en", OLD_PROFILE + "language=en\n", [("tr-TR", "en", "en"), ("tr-TR", "en", "en")]),
        ("kayitli sistem", OLD_PROFILE + "language=system\n", [("tr-TR", "tr", "system"), ("en-US", "en", "system")]),
    ]
    for name, initial, steps in cases:
        profile = tempfile.mkdtemp(prefix="sona-i18n-")
        try:
            if initial is not None:
                os.makedirs(os.path.join(profile, "Telsiz"))
                with open(os.path.join(profile, "Telsiz", "Telsiz.ini"), "w", encoding="utf-8") as f:
                    f.write(initial)
            for n, (system_lang, want_lang, want_pref) in enumerate(steps, 1):
                lang, ini = run(exe, profile, system_lang)
                good = lang == want_lang and preference(ini) == want_pref
                ok &= good
                print(f"  {'OK  ' if good else 'FAIL'} {name} #{n}: system={system_lang} language={lang} preference={preference(ini)}")
        finally:
            shutil.rmtree(profile, ignore_errors=True)
    # all 30 languages: the catalog loads, the interface opens without QML errors (one profile, saved preference changing)
    profile = tempfile.mkdtemp(prefix="sona-i18n-")
    try:
        os.makedirs(os.path.join(profile, "Telsiz"))
        for code in LANGUAGES:
            with open(os.path.join(profile, "Telsiz", "Telsiz.ini"), "w", encoding="utf-8") as f:
                f.write(OLD_PROFILE + f"language={code}\n")
            lang, _ = run(exe, profile, "en-US")
            ok &= lang == code
            if lang != code: print(f"  FAIL language load: {code} -> {lang}")
        print(f"  {len(LANGUAGES)} language load attempts completed")
    finally:
        shutil.rmtree(profile, ignore_errors=True)
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
