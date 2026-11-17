"""Local transcription and assistant sessions, confirmed on the device."""
import audioop,base64,json,os,subprocess,sys,tempfile,threading,time,uuid,wave
from pathlib import Path
import screen_dialog
ROOT=Path(__file__).resolve().parent
sys.path.insert(0,str(ROOT/'voice-deps'))
BUSY=threading.Lock()
SESSIONS={}

def choose_codex_model():
    from codex_usage import Server
    s=Server()
    try:
        models=s.request(9,'model/list',{'limit':100}).get('data',[])
        default=next((x for x in models if x.get('isDefault')),None)
        if not default:raise RuntimeError('Codex 未返回默认模型')
        return default['id']
    finally:s.close()

def run_codex(text,workspace,session):
    result=workspace/('result-'+uuid.uuid4().hex+'.txt')
    common=['--json','--output-last-message',str(result),'--skip-git-repo-check']
    if session:
        command=['codex','exec','resume',*common,'-m',choose_codex_model(),session,'-']
    else:
        command=['codex','exec',*common,'-m',choose_codex_model(),'-C',str(workspace),'-']
    p=subprocess.run(command,input=text,text=True,cwd=workspace,stdout=subprocess.PIPE,stderr=subprocess.PIPE,timeout=1800)
    thread=session
    errors=[]
    for line in p.stdout.splitlines():
        try:
            event=json.loads(line)
            if event.get('type')=='thread.started':thread=str(uuid.UUID(event['thread_id']))
            if event.get('type') in ('error','turn.failed'):
                detail=event.get('error') or event
                if isinstance(detail,dict):detail=detail.get('message') or detail.get('error') or ''
                if detail:errors.append(str(detail))
        except (ValueError,KeyError,TypeError,AttributeError):pass
    answer=result.read_text().strip() if result.exists() else ''
    if result.exists():result.chmod(0o600)
    if p.returncode:
        detail='; '.join(errors[-3:]) or p.stderr.strip()[-1000:] or ('退出码 '+str(p.returncode))
        raise RuntimeError('Codex 任务未完成。\n'+detail)
    if not thread:raise RuntimeError('Codex 没有返回会话编号，无法继续聊天。')
    return answer or '任务已完成，但没有文本输出。',thread

def run_claude(text,workspace,session):
    command=['claude','-p','--output-format','json']
    command+=['--resume',session] if session else ['--session-id',str(uuid.uuid4())]
    p=subprocess.run(command,input=text,text=True,cwd=workspace,stdout=subprocess.PIPE,stderr=subprocess.PIPE,timeout=1800)
    try:result=json.loads(p.stdout)
    except (json.JSONDecodeError,TypeError):raise RuntimeError('Claude Code 未返回有效结果。')
    if p.returncode or result.get('is_error'):raise RuntimeError('Claude Code 任务未完成。'+str(result.get('result') or p.stderr[-1000:]))
    try:thread=str(uuid.UUID(result['session_id']))
    except (KeyError,ValueError,TypeError):raise RuntimeError('Claude Code 没有返回会话编号，无法继续聊天。')
    return str(result.get('result') or '任务已完成，但没有文本输出。'),thread

def run_voice(page,encoded):
    if not BUSY.acquire(timeout=5):return
    wavpath=None
    previous=None
    try:
        raw=base64.b64decode(encoded,validate=True)
        if not 1000<=len(raw)<=128000:raise ValueError('语音数据长度不正确')
        pcm,_=audioop.adpcm2lin(raw,2,None)
        level=audioop.rms(pcm,2);peak=audioop.max(pcm,2)
        if level<5 or peak<30:raise RuntimeError('录音音量过低，请靠近小板重新说话。')
        gain=min(8.0,4000.0/max(level,1),28000.0/max(peak,1))
        if gain>1.0:pcm=audioop.mul(pcm,2,gain)
        fd,wavpath=tempfile.mkstemp(prefix='pet-speech-',suffix='.wav',dir=ROOT/'runtime');os.fchmod(fd,0o600)
        with os.fdopen(fd,'wb') as output:
            with wave.open(output,'wb') as w:w.setnchannels(1);w.setsampwidth(2);w.setframerate(8000);w.writeframes(pcm)
        screen_dialog.status(page,'正在识别语音，请稍候。')
        from faster_whisper import WhisperModel
        model=WhisperModel(str(ROOT/'voice-model'),device='cpu',compute_type='int8',local_files_only=True)
        segments,_=model.transcribe(wavpath,language='zh',beam_size=3,vad_filter=False)
        text=''.join(segment.text for segment in segments).strip()
        if not text:raise RuntimeError('没有识别到语音，请重试。')
        if screen_dialog.show(1,page,text)!=1:return
        screen_dialog.status(page,'任务处理中，请稍候。')
        previous=SESSIONS.pop(page,None)
        if previous:workspace,session=previous
        else:
            (ROOT/'tasks').mkdir(parents=True,exist_ok=True,mode=0o700)
            workspace=Path(tempfile.mkdtemp(prefix=time.strftime('%Y%m%d-%H%M%S-'),dir=ROOT/'tasks'))
            session=None
        answer,session=(run_codex(text,workspace,session) if page==0 else run_claude(text,workspace,session))
        # Continuing is explicitly chosen on the result screen.
        if screen_dialog.show(2,page,answer)==3:SESSIONS[page]=(workspace,session)
    except Exception as exc:
        if previous:SESSIONS[page]=previous
        print('语音任务未完成:',type(exc).__name__,flush=True)
        screen_dialog.show(3,page,str(exc))
    finally:
        if wavpath:
            try:os.unlink(wavpath)
            except OSError:pass
        BUSY.release()

def accept_voice(page,encoded):
    if page not in (0,1):return
    threading.Thread(target=run_voice,args=(page,encoded),daemon=True).start()
