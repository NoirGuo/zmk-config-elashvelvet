"""Prove the Velvet host and Pad get the tested Nano fix. Works on copies only."""
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

SCRIPTS = Path(__file__).resolve().parents[3] / "scripts"
sys.path.insert(0, str(SCRIPTS))
import patch_nano_wake

app, zephyr, watchdog = map(Path, sys.argv[1:])
SHARED = [f"src/studio/{n}.c" for n in ("rpc", "uart_rpc_transport", "gatt_rpc_transport")] + ["src/usb.c"]


def copy(source, names, target):
    for name in names:
        (target / name).parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source / name, target / name)
    return target


with tempfile.TemporaryDirectory() as temporary:
    root = Path(temporary)
    full = [copy(app, SHARED, root / "app"), copy(zephyr, ["kernel/work.c"], root / "zephyr"),
            copy(watchdog, ["src/watchdog_freeze.c"], root / "watchdog")]
    host = copy(app, SHARED, root / "host")
    patch_nano_wake.patch(*full)
    patch_nano_wake.patch_host(host)
    for name in SHARED:
        assert (host / name).read_text() == (full[0] / name).read_text() != (app / name).read_text()
    subprocess.run([sys.executable, SCRIPTS / "test_nano_wake.py", *full], check=True)
print("Velvet host and Pad share the verified Studio and USB freeze fixes")
