#!/usr/bin/env python3
"""Read Codex account rate-limit windows using the local app-server protocol."""
import json
import subprocess
import sys
import threading
import queue

class Server:
    def __init__(self):
        self.proc = subprocess.Popen(['codex','app-server'], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True, bufsize=1)
        self.lines = queue.Queue()
        threading.Thread(target=self._read, daemon=True).start()
        self.request(1,'initialize',{'clientInfo':{'name':'pixel_pet_station','title':'Pixel Pet Station','version':'0.1.0'},'capabilities':None})
        self.send({'method':'initialized','params':{}})
    def _read(self):
        for line in self.proc.stdout:
            try: self.lines.put(json.loads(line))
            except json.JSONDecodeError: pass
    def send(self, item):
        self.proc.stdin.write(json.dumps(item, ensure_ascii=False)+'\n')
        self.proc.stdin.flush()
    def request(self, ident, method, params):
        self.send({'id':ident,'method':method,'params':params})
        while True:
            try: msg=self.lines.get(timeout=15)
            except queue.Empty: raise RuntimeError('Codex app-server 没有响应，请检查登录状态和权限')
            if msg.get('id')==ident:
                if 'error' in msg: raise RuntimeError(str(msg['error']))
                return msg['result']
    def close(self):
        self.proc.terminate()
        try: self.proc.wait(timeout=3)
        except subprocess.TimeoutExpired: self.proc.kill()

def main():
    server=Server()
    try:
        data=server.request(2,'account/rateLimits/read',{})
        rate=(data.get('rateLimitsByLimitId') or {}).get('codex') or data.get('rateLimits') or {}
        def window(key):
            value=rate.get(key)
            if not value or value.get('usedPercent') is None: return None
            return {'remaining_percent':max(0,min(100,100-value['usedPercent'])), 'window_minutes':value.get('windowDurationMins'),'resets_at':value.get('resetsAt')}
        print(json.dumps({'source':'codex_app_server','primary':window('primary'),'secondary':window('secondary'),'credits':rate.get('credits'),'reset_cards':data.get('rateLimitResetCredits')},ensure_ascii=False))
    finally: server.close()
if __name__=='__main__':
    try: main()
    except (OSError, RuntimeError) as exc:
        print(json.dumps({'error':str(exc)},ensure_ascii=False),file=sys.stderr);sys.exit(1)
