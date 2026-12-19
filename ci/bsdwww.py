"""Тестовый «хозяин» драйверов BSD для сценария drvget-bsd: рецепт и сгенерированные файлы (tools/bsd_recipe.py) + зеркало файлов корпуса OpenBSD
под теми же путями и теми же SHA-256, что в рецепте. Возвращает (каталог, имя рецепта, первые 8 знаков хеша набора)."""
import hashlib, os, shutil, struct, subprocess, sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))

def build(name="ne_pci", cset="ne2k", mirror="https://10.0.2.100/bsd", out="ci-out/bsdwww"):
    fetch = subprocess.run([sys.executable, os.path.join(ROOT, "tools/bsd_corpus.py"), "fetch"],
                           capture_output=True, text=True)
    if fetch.returncode:
        if fetch.stderr:
            sys.stderr.write(fetch.stderr)
        raise RuntimeError(f"OpenBSD fixture fetch failed (exit {fetch.returncode})")
    with open(os.path.join(ROOT, "drivers/bsdcorpus/manifest.txt")) as manifest:
        commit = next(line.split()[1] for line in manifest if line.startswith("commit "))
    sysd = os.path.join(ROOT, "build-bsd/corpus", cset, "sys")
    w = os.path.abspath(out); shutil.rmtree(w, ignore_errors=True); os.makedirs(w)
    r = subprocess.run([sys.executable, os.path.join(ROOT, "tools/bsd_recipe.py"), sysd, os.path.join(ROOT, "drivers/bsdcorpus/index.txt"),
                        os.path.join(ROOT, "build-bsd/corpus/pcidevs/sys/dev/pci/pcidevs"), name, commit, w, "--corpus-base", mirror], capture_output=True, text=True)
    if r.returncode:
        sys.stderr.write(r.stderr)
        lines = r.stderr.strip().splitlines()
        detail = f": {lines[-1][:1024]}" if lines else ""
        raise RuntimeError(f"OpenBSD recipe fixture generation failed (exit {r.returncode}){detail}")
    dn = min(os.listdir(w), key=len); d = os.path.join(w, dn)
    rec = open(os.path.join(d, "drvget.rec")).read().splitlines()
    names = ["drvget.rec"]
    for ln in rec:
        p = ln.split()
        if p and p[0] == "file":
            names.append(p[1])
            if p[2].startswith(mirror):                                   # файл корпуса: зеркало под тем же путём
                rel = p[2][len(mirror) + 1:]; dst = os.path.join(w, "bsd", rel); os.makedirs(os.path.dirname(dst), exist_ok=True)
                shutil.copy(os.path.join(sysd, rel), dst)
    h = hashlib.sha256()
    for n in names:                                                       # как dg_set_add в userland/drvget_core.c
        data = open(os.path.join(d, n) if n in os.listdir(d) else os.path.join(w, "bsd", [p[2] for p in (l.split() for l in rec) if p and p[0] == "file" and p[1] == n][0][len(mirror) + 1:]), "rb").read()
        h.update(n.encode() + b"\0" + struct.pack("<Q", len(data)) + data)
    return w, dn, h.hexdigest()[:8]
