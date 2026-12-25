import time, os, sys
sys.path.insert(0, os.path.dirname(__file__)); from phone import *
APP, GAME = 'remixplus.mobile.app', 'net.minetest.minetest'
DATA = f'/sdcard/Android/data/{GAME}/files/Minetest'
def world():
    sh(f'mkdir -p {DATA}/games {DATA}/worlds'); print(adb('push', 'minetest_game', f'{DATA}/games/minetest_game')[-120:], adb('push', 'world', f'{DATA}/worlds/world')[-120:], adb('push', 'minetest.conf', f'{DATA}/minetest.conf')[-120:]); sh(f'chmod -R 777 /sdcard/Android/data/{GAME}')
print(adb('install', '-g', 'luanti.apk')); print(adb('install', '-g', 'app.apk'))
print(sh(f'pm grant {APP} android.permission.WRITE_SECURE_SETTINGS; appops set {APP} REQUEST_INSTALL_PACKAGES allow'))
adb('logcat', '-c'); sh(f'am start -n {APP}/.MainActivity'); time.sleep(20); shot('app'); print(log())
tap('Luanti.*|.*Minetest.*') or sys.exit(1); shot('sheet'); tap('I understand.*'); tap('Install Remix Plus'); time.sleep(12); shot('installing')
tap('OK|Uninstall', 40, True); time.sleep(8); shot('after-uninstall'); tap('Install|Continue', 40, True); time.sleep(15); shot('installed'); print(sh(f'pm path {GAME}'))
world(); adb('logcat', '-c'); tap('Luanti.*|.*Minetest.*'); shot('installed-sheet'); tap('Play with Remix Plus')
for i in range(6): time.sleep(15); shot(f'game-{i}')
print(log('RemixMobile|AndroidRuntime|DEBUG|GLES|minetest|Luanti')[-9000:]); print(nodes()[:20])
