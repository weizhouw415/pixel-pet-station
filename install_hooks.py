#!/usr/bin/env python3
"""Merge event hooks without deleting or modifying any existing entries."""
import json,os,shlex,shutil,sys,tempfile,time
from pathlib import Path
root=Path(__file__).resolve().parent
exe=shlex.quote(sys.executable)
hook=shlex.quote(str(root/'pet_event.py'))
backup=root/'config-backups'
backup.mkdir(mode=0o700,exist_ok=True)
common=['SessionStart','UserPromptSubmit','PreToolUse','PostToolUse','PermissionRequest','Stop','SessionEnd']
for provider,path in [('codex',Path.home()/'.codex/hooks.json'),('claude',Path.home()/'.claude/settings.json')]:
    before=path.read_text() if path.exists() else '{}'
    data=json.loads(before); hooks=data.setdefault('hooks',{})
    command=f'{exe} {hook} {provider}'
    events=common+(['StopFailure'] if provider=='claude' else ['Interrupt'])
    changed=False
    for event in events:
        groups=hooks.setdefault(event,[])
        if any(h.get('command')==command for g in groups for h in g.get('hooks',[])):continue
        groups.append({'hooks':[{'type':'command','command':command}]});changed=True
    if not changed:continue
    backup_file=backup/(provider+'-hooks-before-'+str(int(time.time()))+'.json')
    backup_file.write_text(before); backup_file.chmod(0o600)
    fd,tmp=tempfile.mkstemp(prefix='.pet-hook-',dir=path.parent)
    try:
        os.fchmod(fd,0o600)
        with os.fdopen(fd,'w') as f:json.dump(data,f,ensure_ascii=False,indent=2);f.write('\n')
        os.replace(tmp,path)
    finally:
        if os.path.exists(tmp):os.unlink(tmp)
    print(provider+': installed')
