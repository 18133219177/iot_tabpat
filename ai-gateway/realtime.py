"""Bounded SSE assembly and a cancellable sentence feed for one reply."""
import json
import queue
import re
import threading
import time


class SpeechCancelled(Exception):
    pass


class ReplyFeed:
    def __init__(self):
        self.pending = queue.Queue(maxsize=32)
        self.cancelled = threading.Event()
        self.finished = threading.Event()
        self.error = None
        self.total = 0

    def put(self, text):
        if self.cancelled.is_set():
            return
        self.total += len(text)
        if self.total > 2000:
            raise ValueError('reply exceeds speech limit')
        self.pending.put_nowait(text)

    def finish(self, error=None):
        self.error = error
        self.finished.set()

    def __iter__(self):
        deadline = time.monotonic() + 90
        first = True
        carried = None
        while True:
            if self.cancelled.is_set():
                raise SpeechCancelled()
            if time.monotonic() > deadline:
                raise TimeoutError('reply sentence timeout')
            try:
                part = carried if carried is not None else self.pending.get(timeout=.1)
                carried = None
                # First sentence starts immediately. Later sentences already ready
                # can share one inference call without waiting for more LLM text.
                if not first:
                    while len(part) < 100:
                        try:
                            following = self.pending.get_nowait()
                        except queue.Empty:
                            break
                        if len(part) + len(following) > 100:
                            carried = following
                            break
                        part += following
                first = False
                if self.cancelled.is_set():
                    raise SpeechCancelled()
                yield part
            except queue.Empty:
                if self.finished.is_set():
                    if self.error:
                        raise RuntimeError(self.error)
                    return


class Sentences:
    def __init__(self, emit):
        self.emit = emit
        self.buffer = ''
        self.first_emitted = False

    def push(self, text, final=False):
        self.buffer += text
        if len(self.buffer) > 2000:
            raise ValueError('sentence exceeds text limit')
        while self.buffer:
            # Never speak a partial tone tag, even when split across SSE chunks.
            if self.buffer.lstrip().startswith('[') and ']' not in self.buffer:
                if not final:
                    return
            self.buffer = re.sub(r'\[tone:[^\]\r\n]*\]', '', self.buffer, flags=re.I)
            match = re.search(r'[。！？!?\n；;]|(?<=[A-Za-z])\.(?=\s)', self.buffer)
            cut = match.end() if match else len(self.buffer) if final else 0
            if not cut and not final and not self.first_emitted:
                # Only the first sufficiently long natural clause can start early.
                # Prefer a complete sentence if it is already buffered; ASCII
                # commas (including thousands separators) are never boundaries.
                comma = self.buffer.find('，', 16)
                if comma >= 16:
                    cut = comma + 1
            if not cut:
                return
            part, self.buffer = self.buffer[:cut].strip(), self.buffer[cut:]
            if part:
                self.first_emitted = True
                # Preserve text order and respect the TTS input limit.
                for start in range(0,len(part),100):
                    self.emit(part[start:start+100])


def read_completion(response, on_text=None):
    """Reassemble fragmented tool arguments; require explicit stream completion."""
    content, calls = '', {}
    usage = None
    done = False
    finish = None
    size = 0
    for raw in response:
        size += len(raw)
        if size > 1_000_000:
            raise ValueError('LLM stream too large')
        line = raw.decode('utf-8').strip()
        if not line.startswith('data:'):
            continue
        payload = line[5:].strip()
        if payload == '[DONE]':
            done = True
            break
        data = json.loads(payload)
        if isinstance(data.get('usage'), dict): usage = data['usage']
        if data.get('error'):
            raise RuntimeError('LLM stream error')
        for choice in data.get('choices', []):
            if choice.get('index', 0) != 0:
                continue
            delta = choice.get('delta') or {}
            for tc in delta.get('tool_calls') or []:
                index = tc['index']
                call = calls.setdefault(index, {'id':'', 'type':'function', 'function':{'name':'','arguments':''}})
                call['id'] += tc.get('id') or ''
                fn = tc.get('function') or {}
                for key in ('name', 'arguments'):
                    call['function'][key] += fn.get(key) or ''
            piece = delta.get('content') or ''
            content += piece
            if piece and on_text and not calls:
                on_text(piece)
            if choice.get('finish_reason'):
                finish = choice['finish_reason']
    if not done or finish not in ('stop', 'tool_calls'):
        raise ValueError('LLM stream incomplete')
    msg = {'role':'assistant', 'content':content or None}
    if calls:
        msg['tool_calls'] = [calls[k] for k in sorted(calls)]
    result = {'choices':[{'message':msg}]}
    if usage is not None: result['usage'] = usage
    return result
