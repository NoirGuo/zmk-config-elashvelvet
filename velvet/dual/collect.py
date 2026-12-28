"""CI checks compiled evidence, not merely requested Kconfig options."""
from pathlib import Path
import re
import shutil
import sys
from package import LAYOUT, read_uf2


def collect(mode, build, output, variant=None):
    idle_only = variant == "--idle-only"
    if variant is not None and not idle_only:
        raise ValueError(f"Unknown variant: {variant}")
    artifact = {"left": "velvet_left_dongle", "left_ble": "velvet_left_ble_internal",
                "dongle": "velvet_right_dongle",
                "host": "velvet_right_host_internal"}[mode]
    src = Path(build) / artifact / "zephyr"
    cfg = (src / ".config").read_text().splitlines()
    required = [
        "CONFIG_ZMK_KSCAN_GPIO_MATRIX=y",
        "CONFIG_ZMK_LOW_PRIORITY_THREAD_STACK_SIZE=6000",
        "CONFIG_SYSTEM_WORKQUEUE_STACK_SIZE=4096",
        "CONFIG_HW_STACK_PROTECTION=y", "CONFIG_MPU_STACK_GUARD=y",
        "CONFIG_ZMK_DISPLAY=y", "CONFIG_VELVET_DASHBOARD_DISPLAY=y",
        "CONFIG_ZMK_BACKLIGHT=y", "CONFIG_ZMK_BACKLIGHT_ON_START=y",
        "CONFIG_ZMK_BACKLIGHT_AUTO_OFF_IDLE=y",
        "# CONFIG_ZMK_WATCHDOG is not set",
    ]
    if idle_only:
        required += ["# CONFIG_ZMK_SLEEP is not set", "CONFIG_ZMK_IDLE_TIMEOUT=7200000"]
    else:
        required += ["CONFIG_ZMK_SLEEP=y", "CONFIG_POWEROFF=y"]
    if mode == "left":
        required += ["CONFIG_HWINFO=y", "CONFIG_VELVET_DUAL_LEFT=y", "CONFIG_BT_ID_MAX=2",
                     "# CONFIG_ZMK_SPLIT_ROLE_CENTRAL is not set"]
        start, limit = 0x27000, 0x8b000
    elif mode == "left_ble":
        assert "CONFIG_ZMK_SPLIT_ESB=y" not in cfg
        required += ["CONFIG_HWINFO=y", "CONFIG_VELVET_DUAL_LEFT=y", "CONFIG_BT_ID_MAX=2",
                     "CONFIG_ZMK_SPLIT_BLE=y",
                     "# CONFIG_ZMK_SPLIT_ROLE_CENTRAL is not set"]
        start, limit = 0x8b000, 0xe7000
    else:
        slot = int(mode == "host")
        required += ["CONFIG_VELVET_DUAL_RIGHT=y", f"CONFIG_VELVET_DUAL_SLOT={slot}",
                     "CONFIG_LTO=y", "CONFIG_ISR_TABLES_LOCAL_DECLARATION=y",
                     "CONFIG_LV_DRAW_SW_SUPPORT_L8=y", "CONFIG_LV_DRAW_SW_SUPPORT_I1=y"]
        start, limit = (LAYOUT[f"SLOT_{'B' if slot else 'A'}_{k}"] for k in ("START", "LIMIT"))
        if slot:
            assert "CONFIG_ZMK_SPLIT_ESB=y" not in cfg
            required += ["CONFIG_ZMK_SPLIT_ROLE_CENTRAL=y", "CONFIG_ZMK_USB=y",
                         "CONFIG_ZMK_SPLIT_BLE=y",
                         "CONFIG_ZMK_SPLIT_BLE_CENTRAL_PERIPHERALS=1",
                         "CONFIG_BT_MAX_PAIRED=6", "CONFIG_BT_EXT_ADV_MAX_ADV_SET=2",
                         "CONFIG_BT_OBSERVER=y"]
            for feature in ("POINTING", "CUSTOM_SETTINGS_STUDIO_RPC", "FAST_KEYMAP_STUDIO_RPC",
                            "RUNTIME_TAPDANCE_STUDIO_RPC", "RUNTIME_MACRO_STUDIO_RPC",
                            "RUNTIME_COMBO_STUDIO_RPC", "DEVICE_INFO_STUDIO_RPC",
                            "DEVTOOL_STACK_USAGE"):
                required.append(f"CONFIG_ZMK_{feature}=y")
        else:
            required += ["# CONFIG_ZMK_SPLIT_ROLE_CENTRAL is not set"]
    for expected in required:
        if expected not in cfg:
            raise ValueError(f"{artifact}: missing actual setting {expected}")
    data = read_uf2(src / "zmk.uf2", start, limit)
    if mode != "left":
        # Runtime BUILD_ASSERT also checks these; verify the built DTS as evidence.
        dts = (src / "zephyr.dts").read_text()
        assert 'label = "velvet-dual-mode";' in dts
        if mode == "host":
            layout = dts.split("velvet_layout: velvet_layout {", 1)[1].split("};", 1)[0]
            transform = dts.split("default_transform: keymap_transform_0 {", 1)[1]
            positions = re.search(r"\bmap\s*=\s*<([^>]+)>", transform)[1].split()
            assert len(positions) == layout.count("&key_physical_attrs") == 61
            assert "pad_fn {" not in dts
    symbols = (src / "zmk.map").read_text()
    required_symbols = ["velvet_left_identity", "velvet_link_start"] if mode in ("left", "left_ble") else ["velvet_dual_matrix_event", "velvet_recovery_record"]
    if mode == "host":
        required_symbols += ["velvet_dashboard_receive_local", "velvet_link_start",
                             "velvet_auto_run"]
    if mode in ("host", "dongle"):
        required_symbols.append("ks_page_store")
    if mode == "left":
        required_symbols += ["velvet_esb_restart", "velvet_boot_diag", "velvet_hop_reset"]
    if mode == "left_ble":
        required_symbols += ["velvet_left_reboot_to", "velvet_left_select_identity"]
    if idle_only:
        assert "velvet_arm_matrix_wake" not in symbols
        if mode == "left":
            required_symbols.append("velvet_ack_window")
    else:
        required_symbols.append("velvet_arm_matrix_wake")
    matrix = (src / "zephyr.dts").read_text().split("kscan0: kscan {", 1)[1].split("};", 1)[0]
    assert "wakeup-source;" in matrix and 'diode-direction = "col2row";' in matrix
    for name in required_symbols:
        assert re.search(r"\b" + name + r"\b", symbols), (artifact, name)
    output = Path(output)
    output.mkdir(parents=True, exist_ok=True)
    for old, new in (("zmk.uf2", "image.uf2"), (".config", "config.txt"),
                     ("zephyr.dts", "zephyr.dts"), ("zmk.map", "zmk.map")):
        shutil.copyfile(src / old, output / new)
    print(f"{artifact}: {len(data)} bytes, 0x{start:x}..0x{start+len(data):x}, role/stack/display verified")


if __name__ == "__main__":
    collect(*sys.argv[1:])
