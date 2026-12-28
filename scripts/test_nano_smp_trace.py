"""Exercise generated LE SMP trace hooks in a native test without a radio."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
from patch_nano_smp_trace import patch, SITE

with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    rel = Path("subsys/bluetooth/host/smp.c")
    dest = root / rel
    dest.parent.mkdir(parents=True)
    source = (Path(sys.argv[1]) / rel).read_text()
    dest.write_text(source)
    patch(root)
    patched = dest.read_text()
    patch(root)
    assert dest.read_text() == patched
    sites = json.loads(dest.with_name("velvet_smp_sites.json").read_text())
    lines = source.splitlines()
    for key, item in sites.items():
        assert lines[int(key)-1].strip() in item["context"]
        assert f"velvet_smp_site(smp, {key}," in patched
    hooks = patched[patched.index("static atomic_t velvet_smp_trace"):patched.index("struct bt_smp {")]
    test = root / "test.c"
    test.write_text(r"""
#include <stdint.h>
#include <stdbool.h>
#include <assert.h>
#define CONFIG_BT_MAX_CONN 4
#define BT_SMP_ERR_UNSPECIFIED 8
typedef uint32_t atomic_t;
#define atomic_get(p) (*(p))
static uint32_t atomic_set(atomic_t *p,uint32_t n){uint32_t v=*p;*p=n;return v;}
static bool atomic_cas(atomic_t *p,uint32_t old,uint32_t n){
    if (*p != old) return false;
    *p=n; return true;
}
struct bt_conn { unsigned index; };
#define bt_conn_index(c) ((c)->index)
struct bt_smp {struct {struct {struct bt_conn *conn;} chan;} chan;};
""" + hooks + SITE + r"""
int main(void) {
    struct bt_conn peers[3]={{0},{1},{2}};
    for (int i=0;i<3;i++) {
        struct bt_smp smp={.chan.chan.conn=&peers[i]};
        velvet_smp_note(&peers[i],0x12+i);
        assert(velvet_smp_site(&smp,100,4)==4);
        assert(velvet_smp_site(&smp,3500+i,8)==8);
        velvet_smp_note(&peers[i],0x1c);
        assert(velvet_smp_site(&smp,4600,8)==8);
        velvet_smp_note(&peers[i],0x28);
    }
    for (int i=0;i<3;i++) {
        uint32_t expect=((3500u+i)<<16)|((2u+i)<<8)|0x28;
        assert(velvet_smp_status(&peers[i],false)==expect);
        assert(velvet_smp_status(&peers[i],true)==expect);
        assert(!velvet_smp_status(&peers[i],false));
    }
}
""")
    subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror",
                    str(test), "-o", str(root / "test")], check=True)
    subprocess.run([str(root / "test")], check=True)
    print(f"{len(sites)} SMP sites mapped; reason, opcode, first failure and slot reuse passed")
