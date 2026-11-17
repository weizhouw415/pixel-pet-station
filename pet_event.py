#!/usr/bin/env python3
"""A non-blocking, read-only agent hook; it saves no prompt or tool content."""
import hashlib,json,os,sys,tempfile,time
from pathlib import Path
ROOT=Path(__file__).resolve().parent
EVENTS={'SessionStart':0,'UserPromptSubmit':1,'PreToolUse':1,'PostToolUse':1,'PermissionRequest':2,'Elicitation':2,'Stop':3,'StopFailure':4,'Interrupt':4,'PermissionDenied':4,'SessionEnd':0}
def main():
    provider=sys.argv[1]
    if provider not in ('codex','claude'): return
    event=json.load(sys.stdin)
    status=EVENTS.get(event.get('hook_event_name'))
    if status is None: return
    sid=str(event.get('session_id') or event.get('thread_id') or '')
    if not sid:return
    ident=hashlib.sha256(sid.encode()).hexdigest()[:20]
    directory=ROOT/'runtime'/provider
    directory.mkdir(parents=True,exist_ok=True,mode=0o700)
    target=directory/(ident+'.json')
    if event['hook_event_name']=='SessionEnd' and target.exists():
        try:
            previous=json.loads(target.read_text())
            if previous.get('state') in (3,4) and time.time()-previous.get('time',0)<30:return
        except (OSError, ValueError, TypeError):pass
    data={'state':status,'time':time.time(),'event':event['hook_event_name']}
    fd,tmp=tempfile.mkstemp(dir=directory,prefix='.event-')
    try:
        with os.fdopen(fd,'w') as f: json.dump(data,f)
        os.replace(tmp,target)
    finally:
        if os.path.exists(tmp):os.unlink(tmp)
try: main()
except Exception: pass  # Hooks must never block the underlying agent.
