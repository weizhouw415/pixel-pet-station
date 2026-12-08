#!/usr/bin/env python3
"""Local USB/BLE bridge for the desktop assistant and AI workbench."""
import argparse,base64,binascii,datetime,decimal,json,os,queue,struct,subprocess,sys,threading,time
from pathlib import Path
ROOT=Path(__file__).resolve().parent
sys.path.insert(0,str(ROOT/'vendor'))
import serial
from voice_pipeline import accept_voice
import screen_dialog
from desk_link import DeskLink
from desk_station import DesktopStation

def get_events(provider,now=None):
    now=time.time() if now is None else now
    events=[]
    for path in (ROOT/'runtime'/provider).glob('*.json'):
        try:
            d=json.loads(path.read_text());age=now-float(d['time']);state=int(d['state'])
            if age<0 or state not in range(5):continue
            if state in (3,4) and age>30:state=0
            if state in (1,2) and age>1800:state=0
            events.append(state)
        except (ValueError,OSError,KeyError,TypeError,json.JSONDecodeError):continue
    # Waiting and running sessions take priority; an ended or absent task is idle.
    for state in (2,1,4,3,0):
        if state in events:return state
    return 0

def local_epoch(value):
    """Encode the Mac's local wall time for the board's timezone-free display."""
    if not isinstance(value, (int, float)) or not 0 < value < 0xffffffff:
        return 0
    date = datetime.datetime.fromtimestamp(value, datetime.timezone.utc).astimezone()
    local = int(value + date.utcoffset().total_seconds())
    return local if 0 < local < 0xffffffff else 0


def limits():
    try:
        p=subprocess.run([sys.executable,str(ROOT/'codex_usage.py')],text=True,capture_output=True,timeout=20,check=True)
        data=json.loads(p.stdout)
        windows=[data.get(k) or {} for k in ('primary','secondary')]
        values=[round(x.get('remaining_percent',-1)) for x in windows]
        credit=data.get('credits') or {}
        balance=0xffffffff
        if credit.get('unlimited') is True: balance=0xfffffffe
        elif credit.get('balance') is not None:
            try:
                amount=decimal.Decimal(str(credit['balance']))
                cents=int((amount*100).quantize(decimal.Decimal('1'),rounding=decimal.ROUND_HALF_UP))
                if amount.is_finite() and 0<=cents<0xfffffffe: balance=cents
            except (decimal.DecimalException,ValueError,OverflowError):pass
        reset=data.get('reset_cards') or {}
        count=reset.get('availableCount')
        cards=count if isinstance(count,int) and not isinstance(count,bool) and 0<=count<0xffffffff else 0xffffffff
        return (*values,*(local_epoch(x.get('resets_at')) for x in windows),balance,cards)
    except (OSError,ValueError,TypeError,subprocess.SubprocessError): return (-1,-1,0,0,0xffffffff,0xffffffff)

class Quotas:
    def __init__(self): self.value=(-1,-1,0,0,0xffffffff,0xffffffff);self.fetching=False;self.next=0
    def update(self):
        if self.fetching or time.monotonic()<self.next:return
        self.fetching=True;self.next=time.monotonic()+60
        def run():
            try:
                self.value=limits(); print('额度读取:', '可用' if min(self.value[:2])>=0 else '不可用',flush=True)
            finally:self.fetching=False
        threading.Thread(target=run,daemon=True).start()

class Bluetooth:
    def __init__(self,key):self.key=key;self.proc=None;self.ready=False;self.ack_seen=False;self.last_ack_saved=0;self.events=queue.Queue();self.next_retry=0;self.write_lock=threading.Lock()
    def start(self):
        if self.proc is not None or time.monotonic()<self.next_retry:return
        app=ROOT/'ble-helper/PixelPet Bluetooth.app/Contents/MacOS/PixelPetBluetooth'
        name='PixelPet-'+self.key.hex()[-4:].upper()
        try:
            self.proc=subprocess.Popen([str(app),name],stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=subprocess.STDOUT,text=True,bufsize=1)
            proc=self.proc
            def read():
                for line in proc.stdout:self.events.put((proc,line.strip()))
                self.events.put((proc,'EXIT'))
            threading.Thread(target=read,daemon=True).start()
        except OSError as exc:
            print('蓝牙助手启动失败:',exc,flush=True);self.next_retry=time.monotonic()+15
    def poll(self, desktop, write_usb):
        while True:
            try:proc,event=self.events.get_nowait()
            except queue.Empty:break
            if proc is not self.proc:continue
            if event=='READY':self.ready=True;self.ack_seen=False;self.last_ack_saved=0;print('蓝牙已连接',flush=True)
            elif event.startswith('VOICE_DATA '):
                parts=event.split(' ',2)
                if len(parts)==3 and parts[1] in ('0','1'):accept_voice(int(parts[1]),parts[2])
            elif event.startswith('UI_EVENT '):screen_dialog.accept_event(event.split(' ',1)[1])
            elif event.startswith('DESK_EVENT '):
                try:plain=base64.b64decode(event[11:],validate=True)
                except (ValueError,binascii.Error):continue
                desktop.event(plain)
            elif event.startswith('DESK_USB '):
                packet=event[9:]
                if desktop.transport=='usb' and 84<=len(packet)<=298:
                    write_usb(('D,'+packet+'\n').encode('ascii'))
            elif event in ('UI_SEND_ERROR','UI_AUTH_ERROR'):screen_dialog.disconnected();print('屏幕交互连接异常',flush=True)
            elif event.startswith('VOICE_ERROR'):
                print('语音传输未完成，请重试',flush=True)
                threading.Thread(target=screen_dialog.show,args=(3,0,'语音传输未完成，请靠近电脑后重新录音。'),daemon=True).start()
            elif event=='ACK':
                if not self.ack_seen:print('蓝牙数据回执正常',flush=True);self.ack_seen=True
                if time.monotonic()-self.last_ack_saved>=30:
                    try:(ROOT/'runtime/ble-last-ack').write_text(str(time.time()))
                    except OSError:pass
                    self.last_ack_saved=time.monotonic()
            elif event in ('DISCONNECTED','EXIT') or event.startswith('ERROR'):
                self.ready=False;screen_dialog.disconnected();print('蓝牙:',event,flush=True)
                if event=='EXIT':self.proc=None;self.next_retry=time.monotonic()+15
            elif event in ('SCANNING','CONNECTING','CONNECTED','VOICE_READY','VOICE_BEGIN'):print('蓝牙:',event,flush=True)
    def send(self,a,b,p,w,r1,r2,balance,cards,clock):
        if not self.ready or not self.proc:return False
        payload=self.key+bytes([a,b,255 if p<0 else min(p,100),255 if w<0 else min(w,100)])+struct.pack('<IIIII',r1,r2,balance,cards,clock)
        try:
            with self.write_lock:self.proc.stdin.write(payload.hex()+'\n');self.proc.stdin.flush()
            return True
        except (OSError,BrokenPipeError):self.ready=False;return False

    def send_screen(self,frames):
        if not self.ready or not self.proc:return False
        try:
            with self.write_lock:
                self.proc.stdin.write(''.join('UI '+x+'\n' for x in frames));self.proc.stdin.flush()
            return True
        except (OSError,BrokenPipeError):self.ready=False;return False

    def send_desktop(self, frames, transport):
        command='DESK_USB ' if transport=='usb' else 'DESK '
        if transport=='ble' and not self.ready:
            return False
        return self._send_helper(command, frames)

    def desktop_from_usb(self, packet):
        if len(packet) in (94,102):
            try:data=bytes.fromhex(packet)
            except ValueError:return
            self._send_helper('DESK_IN ',[data])

    def _send_helper(self, command, frames):
        if not self.proc:
            return False
        try:
            with self.write_lock:
                self.proc.stdin.write(''.join(
                    command+base64.b64encode(frame).decode('ascii')+'\n' for frame in frames
                ))
                self.proc.stdin.flush()
            return True
        except (OSError,BrokenPipeError):
            self.ready=False
            return False

def main():
    ap=argparse.ArgumentParser();ap.add_argument('--port',default='/dev/cu.usbmodem1101');args=ap.parse_args()
    try:
        key=(ROOT/'runtime/ble-key').read_bytes()
        if len(key)!=8:raise ValueError('invalid key length')
        ble=Bluetooth(key)
    except (OSError,ValueError) as exc:
        print('蓝牙密钥不可用:',exc,flush=True);ble=None
    screen_dialog.set_sender(ble.send_screen if ble else None)
    station=DesktopStation(ROOT)
    desktop=DeskLink(station,ble.send_desktop if ble else lambda *_:False,local_epoch)
    quotas=Quotas();conn=None;serial_retry=0;last_transport='';next_status=0

    def disconnect_usb():
        nonlocal conn,serial_retry,last_transport
        if conn:
            try:conn.close()
            except OSError:pass
        conn=None
        serial_retry=time.monotonic()+5
        if last_transport=='usb':last_transport=''

    def write_usb(data):
        if not conn:return
        try:conn.write(data)
        except (OSError,serial.SerialException):disconnect_usb()

    while True:
        now=time.monotonic();quotas.update()
        if ble:ble.start();ble.poll(desktop,write_usb)
        station.start()
        if conn is None and now>=serial_retry:
            try:conn=serial.Serial(args.port,115200,timeout=.2,write_timeout=2);print('USB 已连接',flush=True)
            except (OSError,serial.SerialException):serial_retry=now+5
        using_ble=bool(ble and ble.ready)
        if now>=next_status:
            next_status=now+2
            a,b=get_events('codex'),get_events('claude')
            p,w,r1,r2,balance,cards=quotas.value
            clock=local_epoch(time.time())
            using_ble=bool(ble and ble.send(a,b,p,w,r1,r2,balance,cards,clock))
            if using_ble and last_transport!='ble':print('当前连接: 蓝牙',flush=True);last_transport='ble'
            if not using_ble:write_usb(f'P,{a},{b},{p},{w},{r1},{r2},{balance},{cards},{clock}\n'.encode())
        desktop.sync('ble' if using_ble else 'usb' if conn else None,now)
        desktop.poll()
        if conn:
            try:
                for _ in range(15):
                    if not conn.in_waiting:break
                    line=conn.readline().decode('utf8','replace').strip()
                    if line.startswith(('VOICE_DIAG,', 'PET_CLOCK,', 'PET_DESK_READY,')):print(line,flush=True)
                    elif line.startswith('PET_DESK,') and ble and not using_ble:ble.desktop_from_usb(line[9:])
                    elif line=='PET_ACK' and not using_ble and last_transport!='usb':print('当前连接: USB',flush=True);last_transport='usb'
            except (OSError,serial.SerialException):
                disconnect_usb()
        time.sleep(.1)
if __name__=='__main__':main()
