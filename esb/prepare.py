"""Run inside a disposable Actions checkout, only for the five radio targets."""
from pathlib import Path
from shared_radio import patch_radio, preserve_host_reply
from adapter import adapt, HOST_ADDRESS
import sys

HERE = Path(__file__).resolve().parent
PROJECTS = """    - name: zmk-feature-split-esb
      url: https://github.com/damex/zmk-feature-split-esb
      revision: ca139eb679ffb091d04943a5bcb383c44c5af556
    - name: sdk-nrf
      url: https://github.com/badjeff/sdk-nrf
      revision: 79530ea5fcd3ead0df25638e9df979c3d71a5c63
      path: nrf
    - name: nrfxlib
      url: https://github.com/nrfconnect/sdk-nrfxlib
      revision: dfadf17305d8f000eda9aa74a5b9ff1c5647a23e
      path: nrfxlib
    - name: oberon-psa-crypto
      url: https://github.com/nrfconnect/sdk-oberon-psa-crypto
      revision: ncs-v3.1.1
      path: modules/crypto/oberon-psa-crypto
    - name: mbedtls
      url: https://github.com/nrfconnect/sdk-mbedtls
      revision: ncs-v3.1.1
      path: modules/crypto/mbedtls
"""
IDS = {'host': 0, 'left': 0, 'dongle': 1, 'pad': 2, 'nano': 0}

def replace(path, old, new):
    source = path.read_text()
    if source.count(old) != 1:
        raise ValueError(f"Unexpected source in {path}: {old}")
    path.write_text(source.replace(old, new))

def manifest(mode):
    path = Path('pad/config/west.yml' if mode == 'pad' else 'config/west-dependency.yml')
    projects = PROJECTS
    if mode in ('dongle', 'pad'):
        projects = PROJECTS.split('    - name: sdk-nrf')[0] + '      import: true\n'
    replace(path, '  projects:\n', '  projects:\n' + projects)

def install(mode):
    root = Path('pad' if mode == 'pad' else 'dependencies')
    app = root / 'zmk/app'
    # GPIO_ACTIVE_LOW must not depend on a transitive BLE driver include.
    topology = root / 'zmk-feature-kscan-diagnostics/src/topology.c'
    gpio = '#include <zephyr/dt-bindings/gpio/gpio.h>'
    if gpio not in topology.read_text():
        topology.write_text(gpio + '\n' + topology.read_text())
    adapt(mode, root / 'zmk-feature-split-esb', app)
    if mode in ('left', 'host'):
        from grant import bound_disable
        bound_disable(root / "nrf/subsys/esb/esb.c")
        if mode == 'left':
            from grant import track_unacked
            track_unacked(root / "nrf/subsys/esb/esb.c")
        patch_radio(root / 'nrf/subsys/esb/esb.c',
                    root / 'zmk-feature-split-esb/src/timeslot.c')
    overlay = (HERE / 'radio.overlay').read_text()
    if mode != 'pad':
        overlay = overlay.replace('        base-address =', '        tx-power-dbm = <4>;\n        base-address =')
    conf = (HERE / 'radio.conf').read_text()
    if mode not in ('nano', 'host'):
        overlay += '/ { chosen { zmk,esb-self = &velvet_esb_' + mode + '; }; };\n'
    if mode in ('nano', 'left', 'host'):
        conf += (HERE / 'coexist.conf').read_text()
        overlay += '\n&bt_hci_controller { compatible = "nordic,bt-hci-sdc"; status = "okay"; };\n'
    else:
        conf += 'CONFIG_ZMK_BLE=n\n'
    conf += 'CONFIG_ZMK_SPLIT_BLE=n\n'
    if mode == 'left':
        # Keep PTX sequence numbers across grants. Otherwise identical idle
        # keepalives can repeat PID and CRC and look like retransmissions.
        driver = root / 'nrf/subsys/esb/esb.c'
        sdk = driver.read_text()
        reset = 'memset(pids, 0, sizeof(pids));'
        if sdk.count(reset) != 2:
            raise ValueError('Unexpected PTX packet ID reset sites')
        driver.write_text(sdk.replace(reset, '/* Keep PTX PIDs across MPSL grants. */'))
    if mode == 'host':
        preserve_host_reply(root / 'nrf/subsys/esb/esb.c')
        # Only the left is allowed on Velvet Pro. Keep pipe zero and its prefix.
        start = overlay.index('            velvet_esb_dongle:')
        end = overlay.index('\n        };', start)
        overlay = overlay[:start] + overlay[end+1:]
        assert overlay.count('pipe =') == 1 and overlay.count('[4D B6 73 DA]') == 1
        overlay = overlay.replace('[4D B6 73 DA]', '[' + HOST_ADDRESS.hex(' ') + ']')
    if mode == 'nano':
        preserve_host_reply(root / 'nrf/subsys/esb/esb.c', pipes=2)
        conf += 'CONFIG_ZMK_BATTERY_REPORTING=y\nCONFIG_ZMK_WATCHDOG_SPLIT_RELAY=n\nCONFIG_BT_MAX_CONN=1\nCONFIG_BT_MAX_PAIRED=5\n'
    if mode == 'pad':
        cfg = Path('pad/dual/dongle.conf')
        dts = Path('pad/dual/dongle.overlay')
    elif mode == 'nano':
        cfg = Path('esb/nano.conf')
        dts = Path('esb/nano.overlay')
        replace(Path('build.yaml'), '-DCONFIG_ZMK_SPLIT_RELAY_EVENT_DATA_LEN=256',
                f'-DEXTRA_CONF_FILE={cfg.resolve()} -DEXTRA_DTC_OVERLAY_FILE={dts.resolve()} '
                '-DCONFIG_ZMK_SPLIT_RELAY_EVENT_DATA_LEN=256')
    else:
        cfg = Path(f'velvet/dual/{mode}.conf')
        dts = Path('velvet/dual/left_esb.overlay' if mode == 'left' else f'velvet/dual/{mode}.overlay')
        if mode == 'left':
            # 12 x 600us exceeds the first extension deadline of a 10ms grant.
            overlay = overlay.replace('hop-window-ms = <32>;', 'hop-window-ms = <32>;\n        retransmit-count = <3>;')
            assert overlay.count('retransmit-count = <3>;') == 1
    if mode not in ('pad', 'host'):
        build = Path('build.yaml' if mode == 'nano' else 'velvet/dual/build-selected.yaml')
        replace(build, '-DCONFIG_ZMK_SPLIT_RELAY_EVENT_DATA_LEN=256',
                '-DCONFIG_ZMK_SPLIT_RELAY_EVENT_DATA_LEN=24')
    with cfg.open('a') as out:
        out.write('\n' + conf)
    with dts.open('a') as out:
        out.write('\n' + overlay)

def verify(mode, path):
    cfg = Path(path).read_text().splitlines()
    expected = ['CONFIG_ZMK_SPLIT_ESB=y', 'CONFIG_ZMK_SPLIT_ESB_MAX_PAYLOAD=48',
                'CONFIG_ZMK_SPLIT_RELAY_EVENT_DATA_LEN=24','CONFIG_ESB_TX_FIFO_SIZE=8']
    dts = Path(path).with_name('zephyr.dts').read_text()
    assert 'zmk,split-esb' in dts
    if mode not in ('nano', 'host'):
        assert 'zmk,esb-self' in dts and 'velvet_esb_'+mode in dts
        expected.append('CONFIG_ZMK_SPLIT_ESB_PERIPHERAL_TRANSPORT_ESB=y')
    if mode in ('left','nano','host'):
        expected += ['CONFIG_BT_LL_SOFTDEVICE=y', 'CONFIG_ESB_DYNAMIC_INTERRUPTS=y']
    if mode in ('left', 'host'):
        expected += ['CONFIG_MPSL_DYNAMIC_INTERRUPTS=y', 'CONFIG_ESB_SYS_TIMER2=y']
    if mode == 'nano':
        if 'CONFIG_ZMK_WATCHDOG_SPLIT_RELAY=y' in cfg:
            raise ValueError('Watchdog split RPC exceeds the ESB frame')
        expected += ['CONFIG_ZMK_BATTERY_REPORTING=y', 'CONFIG_ZMK_WATCHDOG=y', 'CONFIG_ZMK_WATCHDOG_STUDIO_RPC=y',
                     'CONFIG_ZMK_WATCHDOG_FREEZE_DETECT=y', 'CONFIG_ZMK_SPLIT_ROLE_CENTRAL=y', 'CONFIG_BT_MAX_PAIRED=5']
    if mode == 'host':
        expected += ['CONFIG_ZMK_SPLIT_ROLE_CENTRAL=y', 'CONFIG_ZMK_BLE=y', 'CONFIG_BT_EXT_ADV=y']
        assert 'velvet_esb_left' in dts and 'velvet_esb_pad' not in dts and 'velvet_esb_dongle' not in dts
    if 'CONFIG_ZMK_SPLIT_BLE=y' in cfg:
        raise ValueError('Unexpected BLE split role')
    for setting in expected:
        if setting not in cfg:
            raise ValueError(setting)
    print('ESB radio role verified:', mode)

if __name__ == '__main__':
    op, mode, *args = sys.argv[1:]
    if mode not in IDS:
        raise ValueError(mode)
    {'manifest': manifest, 'install': install, 'verify': verify}[op](mode, *args)
