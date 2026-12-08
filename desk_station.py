"""Launch and supervise the macOS companion for the desktop screen."""

import json
import queue
import subprocess
import threading
import time


class DesktopStation:
    def __init__(self, root):
        self.executable = root / 'desktop-helper/PixelPet Desktop.app/Contents/MacOS/PixelPetDesktop'
        self.process = None
        self.events = queue.Queue(maxsize=64)
        self.codex_results = queue.SimpleQueue()
        self.retry_at = 0
        self.settings = dict(kind='settings', state=3, preview=False)

    def start(self):
        if self.process is not None or time.monotonic() < self.retry_at:
            return
        try:
            process = subprocess.Popen(
                [str(self.executable)],
                stdin=subprocess.PIPE,
                stdout=subprocess.PIPE,
                stderr=subprocess.DEVNULL,
                text=True,
                encoding='utf-8',
                bufsize=1,
            )
        except OSError:
            self.retry_at = time.monotonic() + 15
            return

        self.process = process

        def read_events():
            with process.stdout:
                for line in process.stdout:
                    try:
                        event = json.loads(line)
                    except ValueError:
                        continue
                    if isinstance(event, dict) and event.get('kind') in {
                        'notice', 'launch', 'settings', 'clear', 'badges'
                    }:
                        self.events.put((process, event))
            self.events.put((process, dict(kind='exit')))

        threading.Thread(target=read_events, daemon=True).start()

    def poll(self):
        while True:
            try:
                result = self.codex_results.get_nowait()
            except queue.Empty:
                break
            yield result
        while True:
            try:
                process, event = self.events.get_nowait()
            except queue.Empty:
                return
            if process is not self.process:
                continue
            if event['kind'] == 'exit':
                try:
                    process.stdin.close()
                except OSError:
                    pass
                process.wait()
                self.process = None
                self.retry_at = time.monotonic() + 3
                self.settings = dict(kind='settings', state=3, preview=self.settings['preview'])
                yield dict(kind='clear', all=False)
                yield self.settings
                continue
            if event['kind'] == 'settings':
                self.settings = event
            yield event

    def send(self, command, **fields):
        if self.process is None:
            return False
        try:
            self.process.stdin.write(json.dumps(dict(command=command, **fields)) + '\n')
            self.process.stdin.flush()
            return True
        except OSError:
            return False

    def launch(self, slot, request):
        if slot != 5:
            return self.send('launch', slot=slot, request=request)

        # Open Codex without rebuilding the signed Accessibility helper.
        def open_codex():
            try:
                opened = subprocess.run(
                    ['/usr/bin/open', '-b', 'com.openai.codex'],
                    stdin=subprocess.DEVNULL, capture_output=True, timeout=6,
                )
                result = 0 if opened.returncode == 0 else 2
            except (OSError, subprocess.TimeoutExpired):
                result = 2
            self.codex_results.put(dict(kind='launch', slot=slot, request=request, result=result))

        threading.Thread(target=open_codex, daemon=True).start()
        return True

    def set_preview(self, enabled):
        return self.send('preview', enabled=bool(enabled))

    def set_capture(self, enabled):
        return self.send('capture', enabled=bool(enabled))
