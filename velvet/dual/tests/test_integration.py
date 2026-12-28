"""Exercise Velvet hooks on a disposable copy of the actual ZMK checkout."""
from pathlib import Path
import importlib.util
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[3]


def load(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def test_patch_contract(app):
    patch = load("velvet_patch", ROOT / "velvet/dual/patch_zmk.py")
    paths = ["src/main.c", "src/physical_layouts.c", "src/activity.c",
             "src/split/bluetooth/peripheral.c", "src/split/bluetooth/central.c"]
    originals = {path: (app / path).read_text() for path in paths}
    with tempfile.TemporaryDirectory() as temporary:
        copy = Path(temporary)
        for path, text in originals.items():
            target = copy / path
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_text(text)
        patch.patch(copy)
        once = {path: (copy / path).read_text() for path in paths}
        patch.patch(copy)
        assert once == {path: (copy / path).read_text() for path in paths}
        assert "velvet_link_start" in once["src/main.c"]
        assert "velvet_dual_matrix_event" in once["src/physical_layouts.c"]
        activity = once["src/activity.c"]
        assert activity.index("zmk_pm_suspend_devices()") < activity.index("velvet_arm_matrix_wake();") < activity.index("sys_poweroff();")
        assert activity.index("zmk_pm_resume_devices();") < activity.index("(void)note_activity();")
        test_usb_grace(activity)
        assert "velvet_host_transport_start" in once["src/split/bluetooth/central.c"]
        assert "VELVET_HOST_DISCOVERY" in once["src/split/bluetooth/central.c"]
        assert "VELVET_SCAN_ROLLBACK" in once["src/split/bluetooth/central.c"]
        assert "velvet_left_select_identity" in once["src/split/bluetooth/peripheral.c"]
        assert "velvet_host_ad" in once["src/split/bluetooth/peripheral.c"]
    assert {path: (app / path).read_text() for path in paths} == originals


def test_usb_grace(activity):
    """Run the patched handler: a USB loss after a long idle must not sleep at once."""
    body = activity[activity.index("void activity_work_handler("):activity.index("K_WORK_DEFINE(activity_work,")]
    code = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#define IS_ENABLED(x) x
#define CONFIG_ZMK_SLEEP 1
#define CONFIG_VELVET_DUAL_RIGHT 1
#define CONFIG_VELVET_DUAL_LEFT 0
#define LOG_ERR(...)
enum { ZMK_ACTIVITY_ACTIVE, ZMK_ACTIVITY_IDLE, ZMK_ACTIVITY_SLEEP };
struct k_work;
static struct { uint32_t sleep_ms, idle_ms; } activity_settings = {7200000, 15000};
static uint32_t now, activity_last_uptime; static bool usb; static int off;
static uint32_t k_uptime_get(void) { return now; }
static bool is_usb_power_present(void) { return usb; }
static int set_state(int s) { return s; }
static int note_activity(void) { return 0; }
static int zmk_pm_suspend_devices(void) { return 0; }
static void zmk_pm_resume_devices(void) {}
static int irq_lock(void) { return 0; }
void velvet_arm_matrix_wake(void) {}
static void sys_poweroff(void) { off++; }
""" + body + r"""
static void until(uint32_t end) { for (; now < end; now += 1000) activity_work_handler(NULL); }
int main(void) {
    usb = true; until(36000000); assert(!off);          /* 10 h on USB */
    usb = false; until(36000000 + 7199000); assert(!off); /* hub restart: stay awake */
    until(36000000 + 7203000); assert(off);              /* still sleeps on battery */
    now = 0; off = 0; return 0;
}
"""
    with tempfile.TemporaryDirectory() as temporary:
        source = Path(temporary) / "t.c"
        source.write_text(code)
        subprocess.run(["cc", "-std=gnu11", "-Wall", "-Wno-unused-function", str(source), "-o", temporary + "/t"], check=True)
        subprocess.run([temporary + "/t"], check=True)


def test_pad_files_unchanged():
    expected = {
        "pad/dual/selector.c": "PAD_SLOT_A_START",
        "pad/dual/src/mode_switch.c": "PAD_DUAL_IMAGE_SLOT",
        "pad/dual/layout.h": "#define PAD_SLOT_A_START 0x28000u",
    }
    for path, marker in expected.items():
        assert marker in (ROOT / path).read_text()
    assert "VELVET_" not in (ROOT / "pad/dual/src/mode_switch.c").read_text()


def test_build_arguments():
    prepare = load("velvet_build", ROOT / "velvet/dual/prepare_build.py")
    with tempfile.TemporaryDirectory() as temporary:
        prepare.ROOT = Path(temporary)
        directory = prepare.ROOT / "velvet/dual"
        directory.mkdir(parents=True)
        for mode in ("left", "left_ble", "dongle", "host"):
            generated = prepare.prepare(mode).read_text()
            args = next(line.split(": ", 1)[1].strip("'") for line in generated.splitlines()
                        if "cmake-args: " in line)
            tokens = args.split()
            assert ("-DDTS_EXTRA_CPPFLAGS=-DVELVET_HOST_ONLY=1" in tokens) == (mode == "host")
            selected = [token.split("=", 1)[1] for token in tokens
                        if token.startswith("-DEXTRA_CONF_FILE=")]
            assert len(selected) == 1
            paths = selected[0].split(";")
            assert paths[-1] == str(directory / (mode + ".conf"))
            assert len(paths) == {"left": 1, "left_ble": 1, "dongle": 2, "host": 3}[mode]
            if mode not in ("left", "left_ble"):
                assert str(directory / "display.conf") in paths
            assert all('"' not in path and "'" not in path for path in paths)
            overlay = [token.split("=", 1)[1] for token in tokens
                       if token.startswith("-DEXTRA_DTC_OVERLAY_FILE=")]
            expected_overlay = "left_esb.overlay" if mode == "left" else mode + ".overlay"
            assert overlay == [str(directory / expected_overlay)]


def test_overlay_preprocessing():
    with tempfile.TemporaryDirectory() as temporary:
        fixture = Path(temporary)
        (fixture / "behaviors").mkdir()
        for name in ("runtime_macro", "runtime_tapdance"):
            (fixture / f"behaviors/{name}.dtsi").write_text("")
        for mode in ("dongle", "host"):
            source = fixture / f"{mode}.dts"
            source.write_text('#define RC(keycode) (keycode)\n'
                              f'#include "{mode}.overlay"\n')
            text = subprocess.check_output([
                "cc", "-E", "-P", "-x", "assembler-with-cpp", "-nostdinc",
                "-I", str(fixture), "-I", str(ROOT / "velvet/dual"), str(source),
            ], text=True)
            assert not re.search(r"\b0x[0-9a-fA-F]+[uUlL]+\b", text)
            assert not re.search(r"\b(?:VELVET_RC|RC)\s*\(", text)
            assert 'reg = <0xeb000 0x1000>;' in text
            if mode == "host":
                assert "&default_transform" not in text


def test_host_keymap():
    board = ROOT / "boards/shields/velvet"
    source = (ROOT / "config/velvet.keymap").read_text()
    layout = (board / "velvet-layouts.dtsi").read_text()
    def preprocess(text, host):
        text = re.sub(r"^#include.*$", "", text, flags=re.M)
        return subprocess.check_output(["cc", "-E", "-P", "-x", "assembler-with-cpp",
            *(["-DVELVET_HOST_ONLY=1"] if host else []), "-"], input=text, text=True)
    def layers(host):
        body = preprocess(source, host).split("keymap {", 1)[1]
        assert ("pad_fn" in body) == (not host)
        return [re.findall(r"&\w+[^&]*", b) for b in re.findall(r"bindings\s*=\s*<(.*?)>;", body, re.S)]
    shared, standalone = layers(False), layers(True)
    assert list(map(len, shared)) == [77]*4
    assert list(map(len, standalone)) == [61]*3
    for i, layer in enumerate(standalone):
        assert [v.split() for v in layer] == [v.split() for v in shared[i][:61]]
    assert preprocess(layout, True).count("&key_physical_attrs") == 61
    assert preprocess(layout, False).count("&key_physical_attrs") == 77
    def coords(name):
        return re.findall(r"RC\(\d+,\d+\)", (board / name).read_text())
    assert coords("velvet.dtsi") == coords("velvet_nano_dongle.overlay")[:61]


if __name__ == "__main__":
    test_pad_files_unchanged()
    test_build_arguments()
    test_overlay_preprocessing()
    test_host_keymap()
    if len(sys.argv) > 1:
        test_patch_contract(Path(sys.argv[1]))
    print("Velvet integration: Pad isolation, CMake argv paths, patch anchors, BLE split isolation and idempotence passed")
