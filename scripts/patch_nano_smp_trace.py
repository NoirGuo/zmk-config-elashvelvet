"""Nano-only Zephyr diagnostic hooks. Never collect key material or PDU contents."""
import sys
import re
import json
from pathlib import Path

SITE = r"""
static uint8_t velvet_smp_site(struct bt_smp *smp, uint16_t line, uint8_t reason)
{
    struct bt_conn *conn = smp->chan.chan.conn;
    if (conn && reason == BT_SMP_ERR_UNSPECIFIED) {
        atomic_t *entry = &velvet_smp_trace[bt_conn_index(conn)];
        uint32_t old;
        do {
            old = atomic_get(entry);
            if (old >> 16) break;
        } while (!atomic_cas(entry, old, old | ((uint32_t)line << 16)));
    }
    return reason;
}
"""

def patch(root):
    host = Path(root) / "subsys/bluetooth/host"
    path = host / "smp.c"
    text = path.read_text()
    if "velvet_smp_trace" in text:
        return
    def once(anchor, replacement):
        nonlocal text
        if text.count(anchor) != 1:
            raise ValueError(f"Unexpected Zephyr SMP source: {anchor}")
        text = text.replace(anchor, replacement)

    # Index original LE source lines before inserting hooks. The innermost
    # unspecified error wins over its caller and subsequent retries.
    marker = "static int smp_error(struct bt_smp *smp, uint8_t reason)\n{"
    skip = text.count("\n", 0, text.index(marker))
    lines = text.splitlines(keepends=True)
    sites = {}
    func = ""
    for number, line in enumerate(lines, 1):
        if number <= skip:
            continue
        match = re.match(r"^(?:static )?\w+ (\w+)\(", line)
        if match:
            func = match[1]
        if "return BT_SMP_ERR_UNSPECIFIED;" in line:
            line = line.replace("BT_SMP_ERR_UNSPECIFIED",
                f"velvet_smp_site(smp, {number}, BT_SMP_ERR_UNSPECIFIED)")
        elif "smp_error(smp, " in line:
            line = re.sub(r"smp_error\(smp, (\w+)\)",
                lambda m: f"smp_error(smp, velvet_smp_site(smp, {number}, {m[1]}))", line)
        else:
            continue
        if "velvet_smp_site(" not in line or number > 65535:
            raise ValueError(f"Unknown SMP failure expression at {number}")
        sites[number] = {"function": func, "context": "".join(lines[number-4:number]).strip()}
        lines[number-1] = line
    if not {"smp_public_key", "smp_dhkey_check", "bt_smp_recv", "bt_smp_update_keys"} <= {
            entry["function"] for entry in sites.values()}:
        raise ValueError("Missing SMP failure sites")
    text = "".join(lines)
    once(marker, SITE + marker)
    anchor = "struct bt_smp {"
    once(anchor, """/* Per live connection: 0x10 RX opcode, 0x20 local failure,
 * 0x40 peer failure, 0x80 timeout. Low nibble is SMP opcode/reason. */
static atomic_t velvet_smp_trace[CONFIG_BT_MAX_CONN];
uint32_t velvet_smp_status(struct bt_conn *conn, bool reset);
uint32_t velvet_smp_status(struct bt_conn *conn, bool reset)
{
    atomic_t *entry = &velvet_smp_trace[bt_conn_index(conn)];
    return reset ? atomic_set(entry, 0) : atomic_get(entry);
}
static void velvet_smp_note(struct bt_conn *conn, uint8_t code)
{
    if (!conn) return;
    atomic_t *entry = &velvet_smp_trace[bt_conn_index(conn)];
    uint32_t old, next;
    do {
        old = atomic_get(entry);
        next = (old & ~0xffu) | code;
        /* Until the first failure, retain the latest received opcode. */
        if (!(old >> 16) && (code & 0xf0) == 0x10)
            next = (next & ~0xff00u) | ((uint32_t)(code & 15) << 8);
    } while (!atomic_cas(entry, old, next));
}

""" + anchor)
    # Skip the BR/EDR handlers which share these log statements.
    split = text.index("static int smp_error(struct bt_smp *smp, uint8_t reason)\n{")
    prefix, text = text[:split], text[split:]
    marker = 'LOG_DBG("Received SMP code 0x%02x len %u", hdr->code, buf->len);'
    once(marker, marker + '\n\tvelvet_smp_note(chan->conn, 0x10 | (hdr->code & 15));')
    marker = 'LOG_ERR("pairing failed (peer reason 0x%x)", req->reason);'
    once(marker, marker + '\n\tvelvet_smp_note(conn, 0x40 | (req->reason & 15));')
    marker = "static int smp_error(struct bt_smp *smp, uint8_t reason)\n{"
    once(marker, marker + '\n\tvelvet_smp_note(smp->chan.chan.conn, 0x20 | (reason & 15));')
    text = prefix + text
    marker = 'smp_pairing_complete(smp, BT_SMP_ERR_UNSPECIFIED);\n\n\t/* smp_pairing_complete clears flags'
    once(marker, 'velvet_smp_note(smp->chan.chan.conn, 0x80);\n\t' + marker)
    path.with_name("velvet_smp_sites.json").write_text(json.dumps(sites, indent=2))
    # First errors since boot; no key data, no change to crypto return codes.
    marker = 'LOG_ERR("Failed to generate DHKey");'
    once(marker, 'atomic_cas(&velvet_dh_error, 0, err);\n\t\t' + marker)
    text = text.replace("static atomic_t velvet_smp_trace[CONFIG_BT_MAX_CONN];",
        "static atomic_t velvet_dh_error;\n"
        "int velvet_first_dh_error(void);\n"
        "int velvet_first_dh_error(void) { return atomic_get(&velvet_dh_error); }\n"
        "static atomic_t velvet_smp_trace[CONFIG_BT_MAX_CONN];")
    path.write_text(text)

def patch_cmac(root):
    path = Path(root) / "subsys/bluetooth/crypto/bt_crypto_psa.c"
    text = path.read_text()
    if "velvet_first_cmac_error" in text:
        return
    anchor = "int bt_crypto_aes_cmac("
    if text.count(anchor) != 1:
        raise ValueError("Unexpected AES-CMAC backend")
    text = text.replace(anchor, """#include <zephyr/sys/atomic.h>
static atomic_t velvet_cmac_error;
int velvet_first_cmac_error(void);
int velvet_first_cmac_error(void) { return atomic_get(&velvet_cmac_error); }

""" + anchor)
    for marker, result in [('LOG_ERR("Failed to import AES key %d", status);', 'status'),
                           ('LOG_ERR("Failed to compute MAC %d", status);',
                            'status != PSA_SUCCESS ? status : destroy_status')]:
        if text.count(marker) != 1:
            raise ValueError("Unexpected CMAC error path")
        text = text.replace(marker, f"atomic_cas(&velvet_cmac_error, 0, {result});\n\t\t" + marker)
    path.write_text(text)

if __name__ == "__main__":
    patch(sys.argv[1])
    patch_cmac(sys.argv[1])
