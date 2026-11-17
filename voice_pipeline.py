"""Handle authenticated BLE recordings locally; submission always requires user confirmation."""
import audioop,base64,json,os,subprocess,sys,tempfile,threading,time,uuid,wave
from pathlib import Path
ROOT=Path(__file__).resolve().parent
sys.path.insert(0,str(ROOT/"voice-deps"))
BUSY=threading.Lock()

def view_result(title,text):
    dest=ROOT/'runtime'/'voice-result.txt'
    fd=os.open(dest,os.O_WRONLY|os.O_CREAT|os.O_TRUNC,0o600)
    with os.fdopen(fd,'w') as f:f.write(text)
    app=ROOT/'voice-helper/TaskResult.app/Contents/MacOS/TaskResult'
    subprocess.Popen([str(app),title,str(dest)],stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)

def choose_codex_model():
    from codex_usage import Server
    s=Server()
    try:
        models=s.request(9,'model/list',{'limit':100}).get('data',[])
        default=next((x for x in models if x.get('isDefault')),None)
        if not default:raise RuntimeError('Codex 未返回默认模型')
        return default['id']
    finally:s.close()

def run_codex_in_client(text, workspace, model, timeout=1800):
    """Run one confirmed task and open its actual CLI session in Codex."""
    result_path = workspace / 'result.txt'
    command = ['codex', 'exec', '--json', '--output-last-message', str(result_path),
               '--skip-git-repo-check', '-m', model, '-C', str(workspace), '-']
    thread_id = None
    opened = False
    with tempfile.TemporaryFile(mode='w+t', encoding='utf-8') as errors:
        proc = subprocess.Popen(command, cwd=workspace, stdin=subprocess.PIPE,
                                stdout=subprocess.PIPE, stderr=errors, text=True, bufsize=1)
        def read_events():
            nonlocal thread_id, opened
            for line in proc.stdout:
                try:
                    event = json.loads(line)
                    if event.get('type') == 'thread.started' and thread_id is None:
                        thread_id = str(uuid.UUID(event['thread_id']))
                    elif event.get('type') == 'turn.started' and thread_id and not opened:
                        try:
                            subprocess.run(['/usr/bin/open', '-b', 'com.openai.codex',
                                            'codex://threads/' + thread_id],
                                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                                           timeout=10, check=True)
                            opened = True
                        except (OSError, subprocess.SubprocessError) as error:
                            print('无法自动打开 Codex 聊天:', error, flush=True)
                except (ValueError, KeyError, TypeError, AttributeError):
                    continue
        reader = threading.Thread(target=read_events, daemon=True)
        reader.start()
        try:
            proc.stdin.write(text)
            proc.stdin.close()
            proc.wait(timeout=timeout)
        except BaseException:
            proc.kill()
            proc.wait()
            raise
        finally:
            reader.join(timeout=12)
            proc.stdout.close()
        errors.seek(0)
        error_text = errors.read()[-4000:]
    if result_path.exists():
        result_path.chmod(0o600)
        response = result_path.read_text().strip()
    else:
        response = ''
    if not response:
        response = ('任务未完成。\n' + error_text if proc.returncode else '任务已完成，但没有文本输出。')
        result_path.write_text(response)
        result_path.chmod(0o600)
    if thread_id:
        # Store only the identifier, never the user's prompt or transcription.
        (workspace / 'codex-thread.txt').write_text(thread_id + '\n')
        (workspace / 'codex-thread.txt').chmod(0o600)
    return proc.returncode, response

def run_voice(page,encoded):
    if not BUSY.acquire(blocking=False):return
    wavpath=None;transcript_path=None
    try:
        raw=base64.b64decode(encoded,validate=True)
        if not 1000<=len(raw)<=128000:raise ValueError('语音数据长度不正确')
        pcm,_=audioop.adpcm2lin(raw,2,None)
        level=audioop.rms(pcm,2);peak=audioop.max(pcm,2)
        if level<5 or peak<30:raise RuntimeError('录音音量过低，请靠近小板重新说话。')
        gain=min(8.0,4000.0/max(level,1),28000.0/max(peak,1))
        if gain>1.0:pcm=audioop.mul(pcm,2,gain)
        print(f'语音诊断: 时长 {len(pcm)/16000:.1f} 秒，音量 {level}，增益 {gain:.1f}',flush=True)
        fd,wavpath=tempfile.mkstemp(prefix='pet-speech-',suffix='.wav',dir=ROOT/'runtime');os.fchmod(fd,0o600)
        with os.fdopen(fd,'wb') as output:
            with wave.open(output,'wb') as w:w.setnchannels(1);w.setsampwidth(2);w.setframerate(8000);w.writeframes(pcm)
        from faster_whisper import WhisperModel
        model=WhisperModel(str(ROOT/'voice-model'),device='cpu',compute_type='int8',local_files_only=True)
        segments,_=model.transcribe(wavpath,language='zh',beam_size=3,vad_filter=False)
        transcription=''.join(segment.text for segment in segments).strip()
        if not transcription:raise RuntimeError('没有识别到语音，请重试。')
        fd,transcript_path=tempfile.mkstemp(prefix='pet-text-',suffix='.txt',dir=ROOT/'runtime');os.fchmod(fd,0o600)
        with os.fdopen(fd,'w') as f:f.write(transcription)
        app=ROOT/'voice-helper/SpeechConfirm.app/Contents/MacOS/SpeechConfirm'
        result=subprocess.run([str(app),transcript_path,str(page)],stdout=subprocess.PIPE,stderr=subprocess.DEVNULL,text=True,timeout=180)
        if result.returncode:raise RuntimeError('语音识别程序未正常运行')
        obj=json.loads(result.stdout.strip());status=obj.get('status')
        if status in ('cancelled','empty'):return
        if status!='confirmed':raise RuntimeError({'speech_permission_denied':'请在系统设置中允许“像素宠物语音”使用语音识别。','on_device_unavailable':'本机中文离线语音识别不可用，请检查 macOS 语言和听写设置。','recognition_error':'语音识别失败，请重试。'}.get(status,'语音识别未完成'))
        text=obj.get('text','').strip()
        if not text:return
        workspace=ROOT/'tasks'/time.strftime('%Y%m%d-%H%M%S')
        workspace.mkdir(parents=True,exist_ok=False,mode=0o700)
        if page==0:
            model=choose_codex_model()
            label='Codex 语音任务'
            returncode,response=run_codex_in_client(text,workspace,model)
        elif page==1:
            command=['claude','-p','--output-format','text']
            label='Claude Code 语音任务'
            p=subprocess.run(command,input=text,text=True,cwd=workspace,stdout=subprocess.PIPE,stderr=subprocess.PIPE,timeout=1800)
            returncode=p.returncode
            response=p.stdout.strip() or ('任务未完成。\n'+p.stderr[-4000:] if p.returncode else '任务已完成，但没有文本输出。')
            (workspace/'result.txt').write_text(response);(workspace/'result.txt').chmod(0o600)
        else:raise ValueError('无效助手选择')
        view_result(label+('完成' if returncode==0 else '未完成'),response)
    except Exception as e:
        view_result('语音任务未完成',str(e))
    finally:
        for path in (wavpath,transcript_path):
            if path:
                try:os.unlink(path)
                except OSError:pass
        BUSY.release()

def accept_voice(page,encoded):
    if page not in (0,1):return
    threading.Thread(target=run_voice,args=(page,encoded),daemon=True).start()
