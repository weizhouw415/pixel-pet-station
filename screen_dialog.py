"""Authenticated screen dialogue over the Bluetooth helper; no text is logged."""
import base64,queue,re,secrets,struct,threading

_sender=None
_lock=threading.Lock()
_pending={}

def set_sender(sender):
    global _sender
    _sender=sender

def accept_event(encoded):
    try:
        data=base64.b64decode(encoded,validate=True)
        if len(data)!=5:return
        ident,action=struct.unpack('<IB',data)
        with _lock: waiter=_pending.get(ident)
        if waiter:
            try:waiter.put_nowait(action)
            except queue.Full:pass
    except (ValueError,TypeError):pass

def disconnected():
    with _lock: waiters=list(_pending.values())
    for waiter in waiters:
        try:waiter.put_nowait(255)
        except queue.Full:pass

def supported(text):
    return all(c in '\n\r\t' or 0x20<=ord(c)<=0x7e or 0x3000<=ord(c)<=0x303f or 0x4e00<=ord(c)<=0x9fff or 0xff01<=ord(c)<=0xff5e for c in text)

def status(target,text):
    if not _sender or target not in (0,1):return False
    data=text.encode('utf-8');ident=secrets.randbits(32)
    if len(data)>100:return False
    frame=struct.pack('<BIBHH',4,ident,target,0,len(data))+data
    return _sender([base64.b64encode(frame).decode('ascii')])

def _show_page(mode,target,text,timeout=1800):
    if mode not in (1,2,3) or target not in (0,1):return None
    text=text.replace('\t','    ').replace('\r','')
    # Never ask for approval of text that the device cannot faithfully display.
    if mode==1 and (not supported(text) or len(text.encode('utf-8'))>2500):
        show(3,target,'识别文字含有屏幕不支持的字符或太长，请取消并重新录音。',timeout=120)
        return None
    text=''.join(c if supported(c) else '?' for c in text)
    data=text.encode('utf-8')
    if len(data)>3000:
        data=data[:2900].decode('utf-8','ignore').encode('utf-8')+'\n\n（内容过长，已截断）'.encode('utf-8')
    ident=secrets.randbits(32);waiter=queue.Queue(maxsize=1)
    with _lock:_pending[ident]=waiter
    try:
        if not _sender:return None
        frames=[]
        for offset in range(0,max(len(data),1),100):
            header=struct.pack('<BIBHH',mode,ident,target,offset,len(data))
            frames.append(base64.b64encode(header+data[offset:offset+100]).decode('ascii'))
        if not _sender(frames):return None
        try:action=waiter.get(timeout=timeout)
        except queue.Empty:return None
        return action if action in ((0,1) if mode==1 else ((2,3,4,5) if mode==2 else (2,))) else None
    finally:
        with _lock:_pending.pop(ident,None)


def _inline(text):
    # Protect inline code so its literal punctuation survives formatting.
    pieces = re.split(r"(`+[^`\n]+`+)", text)
    for i, piece in enumerate(pieces):
        if i % 2:
            pieces[i] = piece.strip('`')
            continue
        piece = re.sub(r"!?\[([^]\n]*)\]\([^()\n]*\)", r"\1", piece)
        piece = re.sub(r"(\*\*|__|~~)(?=\S)(.+?)(?<=\S)\1", r"\2", piece)
        piece = re.sub(r"(?<!\w)([*_])(?=\S)(.+?)(?<=\S)\1(?!\w)", r"\2", piece)
        pieces[i] = re.sub(r"\\([!#*_~+`>\[\]\\-])", r"\1", piece)
    return ''.join(pieces)


def _markdown_rows(text):
    fence = None
    paragraph = []

    def flush():
        if paragraph:
            yield 'P', ' '.join(paragraph)
            paragraph.clear()

    for line in text.expandtabs(4).splitlines():
        stripped = line.strip()
        marker = re.match(r"^(`{3,}|~{3,})(.*)$", stripped)
        if fence:
            if marker and marker[1].startswith(fence) and not marker[2].strip():
                fence = None
            else:
                yield 'C', line or ' '
            continue
        if marker:
            yield from flush()
            fence = marker[1]
            continue
        heading = re.match(r"^#{1,6}\s+(.+?)\s*#*$", stripped)
        item = re.match(r"^([-+*]|\d+[.)])\s+(.*)$", stripped)
        if not stripped:
            yield from flush()
        elif heading:
            yield from flush()
            yield 'H', _inline(heading[1])
        elif item:
            yield from flush()
            prefix = '- ' if item[1] in '-+*' else item[1] + ' '
            yield 'L', prefix + _inline(item[2])
        elif stripped.startswith('>'):
            yield from flush()
            yield 'Q', _inline(stripped.lstrip('> '))
        elif re.fullmatch(r"(?:-{3,}|\*{3,}|_{3,})", stripped):
            yield from flush()
        else:
            paragraph.append(_inline(stripped))
    yield from flush()


def _result_pages(text):
    # Cap LVGL objects and text allocation per page. Preserve Unicode boundaries.
    pages, page = [], []
    size = 0
    for style, row in _markdown_rows(text):
        while row:
            prefix = row.encode('utf-8')[:1000].decode('utf-8', 'ignore')
            row = row[len(prefix):]
            entry = style + '|' + prefix
            length = len(entry.encode('utf-8')) + 1
            if page and (size + length > 2400 or len(page) == 12):
                pages.append('\n'.join(page))
                page, size = [], 0
            page.append(entry)
            size += length
    if page or not pages:
        pages.append('\n'.join(page))
    return pages


def show(mode,target,text,timeout=1800):
    if mode!=2:return _show_page(mode,target,text,timeout)
    pages = _result_pages(text)
    page = 0
    while True:
        display = f'PAGE {page+1}/{len(pages)}\n' + pages[page]
        action = _show_page(mode,target,display,timeout)
        if action==4:page=max(0,page-1)
        elif action==5:page=min(len(pages)-1,page+1)
        else:return action
