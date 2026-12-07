"""Atomic, non-secret per-device voice preferences."""
import json
import os
import threading
from pathlib import Path

TONES = ('calm', 'happy', 'gentle')


class VoiceSettings:
    def __init__(self, path):
        self.path = Path(path)
        self.lock = threading.RLock()
        self.values = {}
        if self.path.exists():
            data = json.loads(self.path.read_text(encoding='utf-8'))
            if not isinstance(data, dict):
                raise ValueError('invalid voice settings file')
            self.values = {k:v for k,v in data.items() if isinstance(k,str) and v in TONES}

    def get(self, device):
        with self.lock:
            return self.values.get(device, 'calm')

    def set(self, device, tone):
        if not isinstance(device,str) or not device or tone not in TONES:
            raise ValueError('invalid voice preference')
        with self.lock:
            if self.values.get(device) == tone:
                return
            updated = {**self.values, device:tone}
            temp = self.path.with_suffix('.tmp')
            try:
                with temp.open('w', encoding='utf-8') as out:
                    json.dump(updated, out, ensure_ascii=False)
                    out.flush()
                    os.fsync(out.fileno())
                os.replace(temp, self.path)
            finally:
                temp.unlink(missing_ok=True)
            self.values = updated
