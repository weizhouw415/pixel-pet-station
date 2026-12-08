"""Wire format for the desktop assistant. The Mac helper seals each packet."""

import secrets
import struct

import screen_dialog

TO_BOARD = 0xB5
FROM_BOARD = 0xB4
MAX_CHUNK = 93  # 120 bytes including the session, sequence and notice header.


def screen_text(value, limit):
    """Keep UTF-8 boundaries and replace characters missing from the LCD font."""
    text = ' '.join(str(value or '').split())
    text = ''.join(c if screen_dialog.supported(c) else '?' for c in text)
    return text.encode('utf-8')[:limit].decode('utf-8', 'ignore').encode('utf-8')


class DeskLink:
    def __init__(self, station, sender, local_epoch):
        self.station = station
        self.sender = sender
        self.local_epoch = local_epoch
        self.session = secrets.token_bytes(8)
        self.sequence = 0
        self.seen = set()
        self.transport = None
        self.state = 3
        self.preview = False
        self.notice_id = secrets.randbelow(1 << 31)
        self.next_sync = 0
        self.badges = bytes(5)

    def _send(self, payloads):
        if self.transport is None:
            return False
        frames = []
        for payload in payloads:
            self.sequence += 1
            frames.append(self.session + struct.pack('<I', self.sequence) + payload)
        return self.sender(frames, self.transport)

    def _heartbeat(self):
        self._send([bytes((0x10, self.preview, self.state)), b"\x14" + self.badges])

    def sync(self, transport, now):
        if transport != self.transport:
            self.transport = transport
            self.next_sync = 0
            if transport is not None:
                self._heartbeat()
                self._send([b'\x13'])
                self.next_sync = now + 2
        if transport is not None and now >= self.next_sync:
            self._heartbeat()
            self.next_sync = now + 2

    def event(self, plain):
        if len(plain) not in (18, 22) or plain[:8] != self.session:
            return
        nonce, action = plain[8:16], plain[16]
        if nonce in self.seen:
            return
        if len(self.seen) >= 4096:
            self.session = secrets.token_bytes(8)
            self.sequence = 0
            self.seen.clear()
            self._heartbeat()
            return
        self.seen.add(nonce)
        if action == 1 and len(plain) == 22 and plain[21] < 6:
            request = struct.unpack_from('<I', plain, 17)[0]
            if not self.station.launch(plain[21], request):
                self._send([struct.pack('<BIB', 0x12, request, 2)])
        elif action in (2, 3) and len(plain) == 18 and plain[17] <= 1:
            enabled = bool(plain[17])
            if action == 2:
                self.preview = enabled
                if not enabled:
                    self._send([b'\x13'])
                self.station.set_preview(enabled)
            else:
                if not enabled:
                    self.state = 0
                    self.badges = bytes(5)
                    self._send([b'\x13\x01'])
                self.station.set_capture(enabled)
            self._heartbeat()

    def poll(self):
        for event in self.station.poll():
            kind = event.get('kind')
            if kind == 'settings':
                state = event.get('state')
                if state not in range(4):
                    continue
                self.state = state
                if state != 2:
                    self.badges = bytes(5)
                self.preview = event.get('preview') is True
                self._heartbeat()
                if state != 2 or not self.preview:
                    self._send([b'\x13'])
            elif kind == 'badges' and self.state == 2:
                values = event.get('values')
                if isinstance(values, list) and len(values) == 5 and all(
                    type(value) is int and (0 <= value <= 100 or value == 255) for value in values
                ):
                    self.badges = bytes(values)
                    self._send([b'\x14' + self.badges])
            elif kind == 'clear':
                self._send([b'\x13\x01' if event.get('all') else b'\x13'])
            elif kind == 'launch':
                self._send([struct.pack('<BIB', 0x12, event['request'], event['result'])])
            elif kind == 'notice' and self.state == 2:
                self._notice(event)

    def _notice(self, event):
        app = event.get('source')
        if app not in range(5) or self.transport is None:
            return
        if self.preview:
            title = screen_text(event.get('title'), 96)
            body = screen_text(' / '.join(
                line for line in (event.get('subtitle'), event.get('body')) if line
            ), 480 - len(title))
        else:
            title = body = b''
        text = title + body
        self.notice_id = (self.notice_id % 0xFFFFFFFF) + 1
        stamp = self.local_epoch(event.get('time'))
        self._send([
            struct.pack('<BIBIHHB', 0x11, self.notice_id, app, stamp, offset,
                        len(text), len(title)) + text[offset:offset + MAX_CHUNK]
            for offset in range(0, max(1, len(text)), MAX_CHUNK)
        ])
