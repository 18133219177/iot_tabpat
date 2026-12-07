"""Local Chinese TTS and acknowledged, bounded PCM transfer over existing MQTTS."""
import io
import json
import os
from pathlib import Path
import queue
import re
import struct
import subprocess
import tempfile
import threading
import uuid
import urllib.error
import wave
import zlib
import time
from concurrent.futures import ThreadPoolExecutor
import doubao_tts
import local_tts
import stream_transport
from realtime import ReplyFeed, SpeechCancelled
from functools import partial

MAX_PCM = 1440000  # 45 seconds at 16 kHz, PCM16 mono
CHUNK = 8000


def spoken_text(text):
    text = re.sub(r'[\U00010000-\U0010ffff\u2600-\u27ff\ufe0f]', '', text)
    return re.sub(r'[*`#_]', '', text).strip()


def read_pcm(wav):
    with wave.open(io.BytesIO(wav), 'rb') as w:
        if (w.getnchannels(), w.getsampwidth(), w.getframerate(), w.getcomptype()) != (1, 2, 16000, 'NONE'):
            raise ValueError('TTS must produce 16 kHz mono PCM16')
        pcm = w.readframes(w.getnframes())
    validate_pcm(pcm)
    return pcm


def validate_pcm(pcm):
    if not pcm or len(pcm) % 2 or len(pcm) > MAX_PCM:
        raise ValueError('音频为空、格式无效或超过45秒，未截断播放；请让回复简短一些')


def audio_packets(pcm, transfer_id):
    validate_pcm(pcm)
    crc = zlib.crc32(pcm)
    for offset in range(0, len(pcm), CHUNK):
        yield struct.pack('<4sIIII', b'TTS1', transfer_id, offset, len(pcm), crc) + pcm[offset:offset+CHUNK]


def split_utterance(text):
    """Bound the first spoken clause without splitting decimal punctuation."""
    text = spoken_text(text)
    parts, start = [], 0
    for i, char in enumerate(text):
        length = i + 1 - start
        decimal = char == '.' and i > 0 and i+1 < len(text) and text[i-1].isdigit() and text[i+1].isdigit()
        boundary = char in '。！？!?；;\n' or (char == '.' and not decimal)
        first_clause = not parts and length >= 12 and char in '，,：:'
        if boundary or first_clause or length >= 40:
            end = i+1
            if length >= 40 and i+1 < len(text) and (char.isdigit() or char == '.') and (text[i+1].isdigit() or text[i+1] == '.'):
                number_start = i
                while number_start > start and (text[number_start-1].isdigit() or text[number_start-1] == '.'):
                    number_start -= 1
                if number_start > start: end = number_start
                elif length < 120: continue
            parts.append(text[start:end]); start = end
    if start < len(text): parts.append(text[start:])
    merged, prefix = [], ''
    for part in parts:
        if any(c.isalnum() for c in part):
            merged.append(prefix + part); prefix = ''
        elif merged:
            merged[-1] += part
        else:
            prefix += part
    return merged


def publish_audio(client, topic, pcm, transfer_id, stop=None):
    """Bounded QoS1 pipeline: four ordered packets per network round-trip."""
    pending = []
    for packet in audio_packets(pcm, transfer_id):
        if stop is not None and stop.is_set(): break
        info = client.publish(topic, packet, qos=1, retain=False)
        pending.append(info)
        if len(pending) == 4:
            for message in pending:
                message.wait_for_publish(timeout=10)
                if not message.is_published(): raise RuntimeError('语音传输超时')
            pending.clear()
    for message in pending:
        message.wait_for_publish(timeout=10)
        if not message.is_published(): raise RuntimeError('语音传输超时')


def synthesize(text):
    text = spoken_text(text)
    if not text:
        raise ValueError('回复没有可朗读的文字')
    with tempfile.TemporaryDirectory(prefix='iotlab-tts-') as folder:
        source = Path(folder) / 'text.txt'
        output = Path(folder) / 'speech.wav'
        source.write_text(text, encoding='utf-8')
        exe = Path(os.environ.get('WINDIR', 'C:/Windows')) / 'System32/WindowsPowerShell/v1.0/powershell.exe'
        result = subprocess.run([str(exe), '-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass',
                                 '-File', str(Path(__file__).with_name('synthesize.ps1')),
                                 '-InputFile', str(source), '-OutputFile', str(output)],
                                stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=60,
                                creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
        if result.returncode:
            raise RuntimeError('本机中文语音合成失败，请检查 Windows 中文语音组件')
        return read_pcm(output.read_bytes())


class SpeechService:
    def __init__(self, client, state_for, report):
        self.client, self.state_for, self.report = client, state_for, report
        self.queue = queue.Queue(maxsize=4)
        self.lock = threading.RLock()
        self.active = None
        self.jobs = {}
        self.cancelled_requests = {}
        self.prefetch = ThreadPoolExecutor(max_workers=1, thread_name_prefix='tts-prefetch')
        threading.Thread(target=self._worker, name='speech-worker', daemon=True).start()

    def submit(self, dev, req, text, tone='calm'):
        with self.lock:
            self.jobs[(dev,req)] = text if isinstance(text,ReplyFeed) else ReplyFeed()
            if (dev,req) in self.cancelled_requests:
                self.jobs[(dev,req)].cancelled.set()
        try:
            # Report before enqueue: a very fast worker must not be overwritten by queued.
            self.report(dev, req, 'queued', '等待播报')
            self.queue.put_nowait((dev, req, text, tone))
        except queue.Full:
            with self.lock: self.jobs.pop((dev,req),None)
            self.report(dev, req, 'error', '播报队列已满，请稍后再试')

    def _check_cancelled(self, dev, req):
        job = getattr(self, 'jobs', {}).get((dev, req))
        if job is not None and job.cancelled.is_set():
            raise SpeechCancelled()

    def cancel(self, dev, req):
        with self.lock:
            job = self.jobs.get((dev,req))
            self.cancelled_requests[(dev,req)] = time.monotonic()
            if len(self.cancelled_requests)>256:
                self.cancelled_requests.pop(next(iter(self.cancelled_requests)))
            if job is not None: job.cancelled.set()
            current = self.active
            if current and current['dev']==dev and current['req']==req:
                if current.get('stream'):
                    self.client.publish(f'iotlab/{dev}/tts/audio',
                        stream_transport.packet(current['id'],current.get('sent_bytes',0),flags=2),qos=1,retain=False)
                current['result']={'status':'error','detail':'cancelled'}
                current['event'].set()
                if 'progress' in current: current['progress'].set()
        self.report(dev,req,'cancelled','已停止播报')

    def cancel_device(self, dev, except_req=None):
        with self.lock:
            requests=[req for d,req in self.jobs if d==dev and req!=except_req]
        for req in requests: self.cancel(dev,req)

    def on_status(self, dev, raw):
        try:
            data = json.loads(raw)
            if not isinstance(data, dict):
                return
            with self.lock:
                current = self.active
                if not current or dev != current['dev'] or data.get('transfer_id') != current['id']:
                    return
                job = getattr(self,'jobs',{}).get((dev,current['req']))
                if job and job.cancelled.is_set(): return
                played = data.get('played_bytes')
                if isinstance(played,int) and 0 <= played <= current.get('sent_bytes',0):
                    current['played_bytes'] = max(current.get('played_bytes',0),played)
                    if 'progress' in current: current['progress'].set()
                if data.get('status') == 'received' and not current.get('rx_seen'):
                    current['rx_seen'] = True
                    current['first_rx_ms'] = int((time.monotonic() - current.get('started', time.monotonic())) * 1000)
                if data.get('status') in ('received','playing','done','error') and 'first_rx_us' in data:
                    first_us = int(data.get('first_rx_us') or 0)
                    ready_us = int(data.get('ready_us') or 0)
                    write_us = int(data.get('write_us') or 0)
                    end_us = int(data.get('end_us') or 0)
                    dev_buf_ms = round((ready_us - first_us) / 1000, 1) if first_us and ready_us >= first_us else -1
                    dev_hold_ms = round((write_us - ready_us) / 1000, 1) if ready_us and write_us >= ready_us else -1
                    dev_play_ms = round((write_us - first_us) / 1000, 1) if first_us and write_us >= first_us else -1
                    dev_span_ms = round((end_us - first_us) / 1000, 1) if first_us and end_us >= first_us else -1
                    print(
                        f"[tts-device] {current['req']} status={data.get('status')} "
                        f"rx={data.get('rx_bytes', 0)}B played={data.get('played_bytes', 0)}B "
                        f"underruns={data.get('underruns', 0)} | "
                        f"dev_buf_ms={dev_buf_ms} dev_hold_ms={dev_hold_ms} "
                        f"dev_rx_to_play_ms={dev_play_ms} dev_span_ms={dev_span_ms}",
                        flush=True,
                    )
                if data.get('status') in ('done', 'error'):
                    current['result'] = data
                    current['event'].set()
                elif data.get('status') == 'playing':
                    if not current.get('playing_seen'):
                        current['playing_seen'] = True
                        first_play_ms = int((time.monotonic()-current.get('started', time.monotonic()))*1000)
                        current['first_play_ms'] = first_play_ms
                        print(f"[tts-timing] {current['req']} segment={current.get('segment', 1)} first_rx_ms={current.get('first_rx_ms', -1)} first_play_ms={first_play_ms}", flush=True)
                    self.report(dev, current['req'], 'playing', '桌宠正在播报')
        except (ValueError, TypeError):
            return

    def _local_stream(self, text, tone, dev, req):
        deadline = time.monotonic()+20
        emitted = False
        busy_reported = False
        while True:
            self._check_cancelled(dev,req)
            generator = local_tts.stream_synthesize(text,tone)
            try:
                for pcm in generator:
                    emitted = True
                    yield pcm
                return
            except urllib.error.HTTPError as exc:
                if emitted or exc.code != 429 or time.monotonic()>=deadline:
                    raise
                if not busy_reported:
                    self.report(dev,req,'synthesizing','语音服务繁忙，正在等待…')
                    busy_reported = True
                job = getattr(self,'jobs',{}).get((dev,req))
                if job: job.cancelled.wait(.2)
                else: time.sleep(.2)
            finally:
                generator.close()

    def _stream_reply(self, dev, req, parts, tone, started, pcm_source=None):
        """Return False only when nothing was published and fallback is safe."""
        current=dict(dev=dev,req=req,id=uuid.uuid4().int&0xffffffff,
                     event=threading.Event(),progress=threading.Event(),result=None,
                     started=started,played_bytes=0,sent_bytes=0,stream=True)
        with self.lock: self.active=current
        submitted=False
        offset=0
        pending=[]
        topic=f'iotlab/{dev}/tts/audio'
        def flush():
            for info in pending:
                info.wait_for_publish(timeout=10)
                if not info.is_published(): raise RuntimeError('语音流发送超时')
            pending.clear()
        try:
            for part in parts:
                self._check_cancelled(dev,req)
                generator=self._local_stream(part,tone,dev,req) if pcm_source is None else iter([pcm_source(part)])
                try:
                    for pcm in generator:
                        self._check_cancelled(dev,req)
                        if not pcm or len(pcm)%2 or offset+len(pcm)>MAX_PCM:
                            raise ValueError('语音流超过45秒或数据无效')
                        if not submitted:
                            print(f'[tts-timing] {req} first_stream_pcm_ms={int((time.monotonic()-started)*1000)}',flush=True)
                            self.report(dev,req,'sending','正在流式发送 CosyVoice 语音到桌宠')
                        for position in range(0,len(pcm),CHUNK):
                            block=pcm[position:position+CHUNK]
                            deadline=time.monotonic()+12
                            while True:
                                current['progress'].clear()
                                if current['event'].is_set():
                                    raise RuntimeError((current['result'] or {}).get('detail','设备提前结束了语音流'))
                                with self.lock: played=current['played_bytes']
                                if offset+len(block)-played<=stream_transport.CAPACITY: break
                                flush()
                                if time.monotonic()>deadline: raise RuntimeError('设备语音缓冲回执超时')
                                current['progress'].wait(.25)
                            frame=stream_transport.packet(current['id'],offset,block)
                            submitted=True  # Never replay after an uncertain network handoff.
                            with self.lock:
                                self._check_cancelled(dev,req)
                                current['sent_bytes']=offset+len(block)
                                pending.append(self.client.publish(topic,frame,qos=1,retain=False))
                            offset+=len(block)
                            if len(pending)>=4: flush()
                finally:
                    if hasattr(generator,'close'): generator.close()
            self._check_cancelled(dev,req)
            if not submitted: raise ValueError('语音流为空')
            flush()
            with self.lock:
                self._check_cancelled(dev,req)
                info=self.client.publish(topic,stream_transport.packet(current['id'],offset,flags=1),qos=1,retain=False)
            info.wait_for_publish(timeout=10)
            if not info.is_published(): raise RuntimeError('语音流结束标记发送失败')
            print(f'[tts-timing] {req} stream_end_ms={int((time.monotonic()-started)*1000)} bytes={offset}',flush=True)
            if not current['event'].wait(offset/32000+20): raise RuntimeError('未收到流式播放完成回执')
            if current['result']['status']!='done': raise RuntimeError(current['result'].get('detail','流式播放失败'))
            return True
        except Exception:
            self._check_cancelled(dev,req)
            if not submitted:
                with self.lock: self.active=None
                return False
            try:
                self.client.publish(topic,stream_transport.packet(current['id'],offset,flags=2),qos=1,retain=False)
                current['event'].wait(3)
            except Exception: pass
            raise

    def _worker(self):
        while True:
            dev, req, text, tone = self.queue.get()
            following = None
            try:
                self._check_cancelled(dev,req)
                state = self.state_for(dev)
                if not state.get('online'):
                    raise RuntimeError('设备离线，未播报')
                if not state.get('tts'):
                    raise RuntimeError('设备固件尚不支持中文播报')
                if not state.get('power', True) or state.get('vol', 0) == 0:
                    self.report(dev, req, 'skipped', '设备休眠或音量为零，已跳过播报')
                    continue
                started = time.monotonic()
                if isinstance(text, ReplyFeed):
                    self.report(dev,req,'synthesizing','等待首句并生成声音')
                    if not self._stream_reply(dev,req,text,tone,started):
                        raise RuntimeError('首句语音流生成失败')
                    self._check_cancelled(dev,req)
                    self.report(dev,req,'done','桌宠已流式播报')
                    continue
                parts = split_utterance(text)
                if not parts: raise RuntimeError('回复没有可朗读的文字')
                provider = os.environ.get('TTS_PROVIDER', 'doubao')
                use_cloud = provider == 'doubao' and doubao_tts.configured()
                use_cosy = provider == 'cosyvoice'
                synth = partial(local_tts.synthesize, tone=tone) if use_cosy else doubao_tts.synthesize if use_cloud else synthesize
                label = 'CosyVoice 本地语音' if use_cosy else '豆包语音' if use_cloud else '本地语音'
                self.report(dev, req, 'synthesizing', f'正在合成{label}')
                if use_cosy and state.get('tts_stream') and os.environ.get('TTS_STREAM','auto') != '0':
                    s_parts = stream_transport.stream_parts(spoken_text(text))
                    if s_parts and self._stream_reply(dev,req,s_parts,tone,started):
                        self.report(dev,req,'done','桌宠已流式播报')
                        continue
                    use_cosy=False
                    label,synth='本地备用语音',synthesize
                    self.report(dev,req,'synthesizing','本地语音流暂不可用，改用备用语音')
                try:
                    pcm = synth(parts[0])
                except Exception:
                    if not (use_cloud or use_cosy): raise
                    # Fallback only before any speech has played, never replay earlier sentences.
                    label, synth = '本地备用语音', synthesize
                    self.report(dev, req, 'synthesizing', '所选语音暂不可用，改用本地备用语音')
                    pcm = synth(parts[0])
                print(f'[tts-timing] {req} provider={label} first_synthesis_ms={int((time.monotonic()-started)*1000)} segments={len(parts)}', flush=True)
                for index in range(len(parts)):
                    self._check_cancelled(dev,req)
                    # One-sentence lookahead; memory and cloud concurrency are bounded.
                    following = self.prefetch.submit(synth, parts[index+1]) if index+1 < len(parts) else None
                    if state.get('tts_stream'):
                        if not self._stream_reply(dev,req,[parts[index]],tone,started,pcm_source=lambda _:pcm):
                            raise RuntimeError('audio transfer failed')
                        if following is not None: pcm=following.result()
                        continue
                    current = dict(dev=dev, req=req, id=uuid.uuid4().int & 0xffffffff,
                                   event=threading.Event(), result=None, started=started, segment=index+1)
                    with self.lock:
                        self.active = current
                    if index == 0:
                        self.report(dev, req, 'sending', f'正在发送{label}到桌宠')
                    sent = time.monotonic()
                    publish_audio(self.client, f'iotlab/{dev}/tts/audio', pcm, current['id'], current['event'])
                    print(f'[tts-timing] {req} segment={index+1} bytes={len(pcm)} transfer_ms={int((time.monotonic()-sent)*1000)}', flush=True)
                    if not current['event'].wait(len(pcm) / 32000 + 20):
                        raise RuntimeError('未收到设备播放完成回执')
                    if current['result']['status'] != 'done':
                        raise RuntimeError(current['result'].get('detail', '设备播放失败'))
                    if following is not None:
                        pcm = following.result()
                self.report(dev, req, 'done', '桌宠已播报')
            except SpeechCancelled:
                self.report(dev,req,'cancelled','已停止播报')
            except Exception as exc:
                job = self.jobs.get((dev,req))
                if job and job.cancelled.is_set(): self.report(dev,req,'cancelled','已停止播报')
                else: self.report(dev, req, 'error', str(exc))
            finally:
                if following is not None: following.cancel()
                with self.lock:
                    self.active = None
                    self.jobs.pop((dev,req),None)
                self.queue.task_done()
