"""Append bounded history only on Velvet ESB pipes. Pad stays stock."""
from pathlib import Path
import shutil

def patch(src, mode, swap):
    if mode == 'pad':
        return
    shutil.copyfile(Path(__file__).with_name('edges.h'),src/'velvet_edges.h')
    if mode in ('left','dongle'):
        file = src/'esb_peripheral.c'
        swap(file, 'static struct esb_batch batch;', '''static struct esb_batch batch;
#include "velvet_edges.h"
static struct edge_history recent;
static struct k_spinlock history_lock;
static void append_edges(uint8_t *p, int edge) {
    uint8_t route=0;
#if IS_ENABLED(CONFIG_VELVET_DUAL_LEFT)
    extern uint8_t velvet_left_identity(void);
    route=velvet_left_identity();
#endif
    edge_pack(&recent,p,k_uptime_get_32(),k_cycle_get_32(),route,edge);
}
BUILD_ASSERT(ESB_KEEPALIVE_BASE_LENGTH+EDGE_BYTES<=CONFIG_ZMK_SPLIT_ESB_MAX_PAYLOAD);''')
        swap(file, '    return peripheral_keepalive_fill(out, out_size, state, hop_link_cost_x10(), motion_totals,','''    uint8_t n=peripheral_keepalive_fill(out, out_size, state, hop_link_cost_x10(), motion_totals,''')
        swap(file, '                         motion_count);\n}', '''                         motion_count);
    if (n==ESB_KEEPALIVE_BASE_LENGTH && (size_t)n+EDGE_BYTES<=out_size) {
        k_spinlock_key_t lock=k_spin_lock(&history_lock);
        memcpy(out+ESB_KEEPALIVE_BITMAP_OFFSET, peripheral_pressed_bitmap(), ESB_KEEPALIVE_BITMAP_BYTES);
        append_edges(out+n,-1);
        k_spin_unlock(&history_lock,lock);
        n+=EDGE_BYTES;
    }
    return n;
}''')
        swap(file, '    uint8_t wire[ESB_WIRE_MAX_EVENT_SIZE];', '''    uint8_t wire[CONFIG_ZMK_SPLIT_ESB_MAX_PAYLOAD];
    if (event->type==ZMK_SPLIT_TRANSPORT_PERIPHERAL_EVENT_TYPE_KEY_POSITION_EVENT) {
        unsigned pos=event->data.key_position_event.position;
        bool down=event->data.key_position_event.pressed;
        if (pos>=61) return -EINVAL;
        k_spinlock_key_t lock=k_spin_lock(&history_lock);
        peripheral_note_key_event(pos,down);
        size_t n=esb_wire_encode_event(wire,sizeof(wire)-EDGE_BYTES,event);
        if (n) append_edges(wire+n,pos | (down ? 128 : 0));
        k_spin_unlock(&history_lock,lock);
        if (!n) return -EMSGSIZE;
#if IS_ENABLED(CONFIG_VELVET_DUAL_LEFT)
        extern void velvet_key_activity(void);
        velvet_key_activity();
#endif
        return esb_link_send(wire,n+EDGE_BYTES,true);
    }''')
        swap(src/'hop_peripheral.c', '    if (active || searching) {', """    extern bool velvet_recent_key(void);
    if (active || searching || velvet_recent_key()) {""")
        with file.open('a') as out:
            out.write("""
bool velvet_recent_key(void);
bool velvet_recent_key(void) {
    k_spinlock_key_t lock=k_spin_lock(&history_lock);
    bool busy=recent.count && k_uptime_get_32()-recent.tick[0]<EDGE_MS;
    k_spin_unlock(&history_lock,lock);
    return busy;
}
""")
        return
    file=src/'central.c'
    swap(file,'    CENTRAL_INBOUND_KEEPALIVE = 1,','    CENTRAL_INBOUND_KEEPALIVE = 1,\n    CENTRAL_INBOUND_EDGES = 2,')
    anchor='static void central_event_work_fn(struct k_work *work) {'
    swap(file,anchor,'''#include "velvet_edges.h"
static struct edge_cursor cursor[2];
static bool consume_edges(uint8_t pipe, const uint8_t *p, bool key) {
    int remaining=edge_take(&cursor[pipe],p,key);
    if (remaining<0) return false;
    while (remaining) {
        uint8_t e=p[6+ --remaining], pos=e&127;
        bool down=(e&128)!=0;
        if (esb_keepalive_bitmap_get(tracked_positions[pipe],pos)==down) continue;
        esb_keepalive_bitmap_set(tracked_positions[pipe],pos,down);
        forward_key_position(pipe,pos,down);
    }
    return true;
}

'''+anchor)
    anchor='        if (inbound.kind == CENTRAL_INBOUND_KEEPALIVE) {'
    swap(file,anchor,'''        if (inbound.kind==CENTRAL_INBOUND_EDGES) {
            consume_edges(inbound.source,inbound.data.keepalive.data,true);
            continue;
        }
'''+anchor)
    anchor='            replay_position_diff(inbound.source, esb_keepalive_bitmap(keepalive),'
    swap(file,anchor,'''            if (inbound.source<2 && inbound.data.keepalive.length==ESB_KEEPALIVE_BASE_LENGTH+EDGE_BYTES &&
                keepalive[ESB_KEEPALIVE_BASE_LENGTH]==EDGE_TAG &&
                !keepalive[ESB_KEEPALIVE_HELD_COUNT_OFFSET] && !keepalive[ESB_KEEPALIVE_MOTION_COUNT_OFFSET(0)]) {
                if (!consume_edges(inbound.source,keepalive+ESB_KEEPALIVE_BASE_LENGTH,false)) continue;
                inbound.data.keepalive.length=ESB_KEEPALIVE_BASE_LENGTH;
            }
'''+anchor)
    anchor='        if (k_msgq_put(&central_event_msgq, &inbound, K_NO_WAIT) < 0) {\n            LOG_WRN("Dropping event, central event queue full");'
    swap(file,anchor,'''        if (pipe<2 && offset==consumed && length-offset==EDGE_BYTES &&
            event.type==ZMK_SPLIT_TRANSPORT_PERIPHERAL_EVENT_TYPE_KEY_POSITION_EVENT &&
            data[offset]==EDGE_TAG) {
            inbound.kind=CENTRAL_INBOUND_EDGES;
            memcpy(inbound.data.keepalive.data,data+offset,EDGE_BYTES);
            offset=length;
        }
'''+anchor)
