"""Collects Mesa's software Vulkan driver for Android from Termux's official package repositories, with every library it needs."""
import glob, os, re, shutil, subprocess, urllib.request, sys
out = sys.argv[1]; os.makedirs(out, exist_ok=True); os.makedirs('termux', exist_ok=True); packages = {}
for base, comp in (('https://packages.termux.dev/apt/termux-main', 'stable/main'), ('https://packages.termux.dev/apt/termux-x11', 'x11/main')):
    text = urllib.request.urlopen(f'{base}/dists/{comp}/binary-x86_64/Packages').read().decode()
    for block in text.split('\n\n'):
        f = dict(l.split(': ', 1) for l in block.split('\n') if ': ' in l and not l.startswith(' '))
        if 'Package' in f: packages[f['Package']] = (base, f)
print([p for p in packages if 'vulkan' in p or 'mesa' in p])
todo = [next(p for p in packages if re.search('vulkan-icd-swrast|mesa-vulkan.*swrast', p))]; seen = set()
while todo:
    p = todo.pop()
    if p in seen or p not in packages: continue
    seen.add(p); base, f = packages[p]; deb = f'termux/{p}.deb'; urllib.request.urlretrieve(f"{base}/{f['Filename']}", deb); subprocess.check_call(['dpkg-deb', '-x', deb, 'termux/root'])
    todo += [re.split(r'[ |(]', d.strip())[0] for d in f.get('Depends', '').split(',') if d.strip()]
print(sorted(seen))
libs = 'termux/root/data/data/com.termux/files/usr/lib'; system = {'libc.so', 'libm.so', 'libdl.so', 'liblog.so', 'libandroid.so', 'libnativewindow.so', 'libEGL.so', 'libGLESv2.so', 'libsync.so'}
todo = ['libvulkan_lvp.so']; done = set()
while todo:
    n = todo.pop()
    if n in done or n in system: continue
    done.add(n); src = os.path.join(libs, n)
    if not os.path.exists(src): print('missing', n); continue
    dst = os.path.join(out, n); shutil.copy(os.path.realpath(src), dst); subprocess.check_call(['patchelf', '--set-rpath', '/data/local/tmp/lvp', dst])
    todo += subprocess.check_output(['patchelf', '--print-needed', dst], text=True).split()
print(sorted(os.listdir(out)))
