"""Read Pad16 Dongle history via macOS Studio CDC, without changing modes."""
import os,sys,termios,fcntl,struct,select,time,json

def vi(n):
 out=bytearray()
 while n>127:out.append((n&127)|128);n>>=7
 out.append(n);return bytes(out)
def num(k,n):return vi(k*8)+vi(n)
def msg(k,b):return vi(k*8+2)+vi(len(b))+b
def parse(b):
 i=0;out={}
 def read():
  nonlocal i
  n=0;s=0
  while True:
   x=b[i];i+=1;n|=(x&127)<<s;s+=7
   if x<128:return n
 while i<len(b):
  t=read();k=t>>3;w=t&7
  if w==0:v=read()
  elif w==2:n=read();v=b[i:i+n];i+=n
  elif w in (1,5):n=8 if w==1 else 4;v=b[i:i+n];i+=n
  else:raise ValueError(w)
  out.setdefault(k,[]).append(v)
 return out
def one(p,k,d=None):return p.get(k,[d])[0]
if len(sys.argv)!=2 or not sys.argv[1].startswith('/dev/cu.usbmodem'):
 raise SystemExit('usage: python3 read_history.py /dev/cu.usbmodemXXXX')
path=sys.argv[1]
fd=os.open(path,os.O_RDWR|os.O_NOCTTY|os.O_NONBLOCK)
a=termios.tcgetattr(fd);a[0]=a[1]=a[3]=0;a[2]|=termios.CLOCAL|termios.CREAD;a[4]=a[5]=termios.B9600;termios.tcsetattr(fd,termios.TCSANOW,a);fcntl.ioctl(fd,0x80085402,struct.pack('Q',12500));fcntl.ioctl(fd,termios.TIOCMBIS,struct.pack('I',termios.TIOCM_DTR))
time.sleep(0.5)
seq=100;frame=bytearray();started=False;escaped=False

def call(custom):
 global seq,frame,started,escaped
 seq+=1;b=num(1,seq)+msg(100,custom);wire=bytearray([171])
 for x in b:
  if x in (171,172,173):wire.append(172)
  wire.append(x)
 wire.append(173);os.write(fd,wire);end=time.monotonic()+7
 while time.monotonic()<end:
  if not select.select([fd],[],[],0.2)[0]:continue
  for x in os.read(fd,8192):
   if not started:
    if x==171:started=True;frame=bytearray();escaped=False
   elif escaped:frame.append(x);escaped=False
   elif x==172:escaped=True
   elif x==171:frame=bytearray()
   elif x==173:
    started=False;p=parse(bytes(frame));
    response=one(p,1)
    if response:
     p=parse(response)
     if one(p,1)==seq:return parse(one(p,100,b''))
   else:frame.append(x)
 raise TimeoutError('RPC response')

try:
 p=call(msg(1,b'')); subs={}
 for b in parse(one(p,1,b'')).get(1,[]):
  v=parse(b);subs[one(v,2,b'').decode()]=one(v,1,0)
 if 'pad_dual_mode' not in subs:
  raise SystemExit('Not a dual-mode Pad')
 def query(code):
  if code not in (1,3,4,5,6): raise ValueError('read-only')
  p=call(msg(2,num(1,subs['pad_dual_mode'])+msg(2,bytes([8,code]))))
  raw=one(parse(one(parse(one(p,2,b'')),2,b'')),1,b'')
  if len(raw)!=48: raise SystemExit('Pad firmware does not support this diagnostic')
  return raw
 if query(1)[1]!=1: raise SystemExit('Switch Pad to Dongle mode first')
 records=[]
 for index in range(4):
  fields=struct.unpack('<4B8I3i',query(3+index))
  if not fields[0]:continue
  if fields[0]!=1:raise SystemExit('Unknown record version')
  names='version flags disconnect_reason usb_state boot reset_bits last_ms sleep_request_ms connected_ms disconnected_ms adv_ms adv_attempts last_adv_error usb_init_error storage_error'
  entry=dict(zip(names.split(),fields))
  flags='connected_at_snapshot sleep_requested suspend_failed usb_configured_seen adv_failure_seen disconnect_seen connection_seen usb_init_seen'
  entry['flags']=[name for bit,name in enumerate(flags.split()) if fields[1] & (1<<bit)]
  records.append(entry)
 print(json.dumps(records,indent=2))
finally:
 os.close(fd)
