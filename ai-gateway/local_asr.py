"""Local CUDA Whisper ASR client and MIC1 chunked PCM receiver over MQTTS."""
import json
import math
import struct
import threading
import time
import urllib.request
import urllib.error
import zlib

MAX_MIC_PCM = 16000 * 2 * 20  # 20 seconds @ 16 kHz mono PCM16
MIN_MIC_PCM = 16000 * 2 // 4  # 0.25 seconds
SILENCE_RMS_THRESHOLD = 160   # Pure silence floor guard to avoid Whisper hallucination


def pcm16_rms(pcm: bytes) -> float:
    n = len(pcm) // 2
    if n <= 0:
        return 0.0
    step = max(1, n // 4000)
    total = 0.0
    count = 0
    for i in range(0, n, step):
        val = struct.unpack_from('<h', pcm, i * 2)[0]
        total += val * val
        count += 1
    return math.sqrt(total / max(1, count))


def transcribe(pcm: bytes) -> tuple[str, int]:
    if not pcm or len(pcm) % 2 or len(pcm) < MIN_MIC_PCM or len(pcm) > MAX_MIC_PCM:
        raise ValueError('录音长度无效（需 0.25~20 秒 16kHz 单声道 PCM16）')
    req = urllib.request.Request(
        'http://127.0.0.1:9880/transcribe',
        data=pcm,
        headers={'Content-Type': 'application/octet-stream'},
        method='POST',
    )
    with urllib.request.urlopen(req, timeout=30) as resp:
        data = json.loads(resp.read().decode('utf-8'))
    return (data.get('text') or '').strip(), int(data.get('asr_ms', 0))


class MicReceiver:
    """Reassembles MIC1 binary chunks from iotlab/<dev>/mic/audio and runs local ASR."""

    def __init__(self, client, on_utterance, on_status=None):
        self.client = client
        self.on_utterance = on_utterance
        self.on_status = on_status
        self.failed = {}
        self.processing = set()
        self.retry_requests = set()
        self.sequence = 0
        self.closed = threading.Event()
        self.lock = threading.RLock()
        self.active: dict[str, dict] = {}
        self.retired: dict[str, list[int]] = {}
        threading.Thread(target=self._cleanup_loop, daemon=True, name="mic-expiry").start()

    def _report(self, dev_id: str, transfer_id: int, status: str, detail: str = "", retryable=False) -> None:
        with self.lock:
            self.sequence += 1
            body = {'transfer_id': transfer_id, 'status': status, 'detail': detail, 'retryable':retryable, 'seq':self.sequence}
        self.client.publish(
            f'iotlab/{dev_id}/mic/status',
            json.dumps(body, ensure_ascii=False),
            qos=1,
            retain=False,
        )

        if self.on_status:
            self.on_status(dev_id, body)

    def _cleanup_loop(self):
        while not self.closed.wait(2):
            self._expire()

    def _expire(self):
        reports=[]
        with self.lock:
            now=time.monotonic()
            for key, entry in list(self.failed.items()):
                if now >= entry['expires']:
                    del self.failed[key]
                    reports.append((*key, 'error', '录音已过期，请重新按住桌宠说话'))
            for dev, cur in list(self.active.items()):
                if now-cur['updated']>15:
                    self._retire(dev,cur['id']);del self.active[dev]
                    reports.append((dev,cur['id'],'error','录音上传中断，请重新按住桌宠说话'))
        for args in reports:self._report(*args)

    def retry(self, dev, transfer_id, request_id):
        self._expire()
        with self.lock:
            key=(dev,transfer_id)
            if request_id in self.retry_requests:return
            self.retry_requests.add(request_id)
            if len(self.retry_requests)>256:self.retry_requests={request_id}
            busy=dev in self.processing or len(self.processing)>=4
            entry=None if busy else self.failed.pop(key,None)
            if entry is not None:self.processing.add(dev)
            retryable=key in self.failed
        if busy:
            self._report(dev,transfer_id,'error','还有录音正在识别，请稍后重试',retryable=retryable)
            return
        if entry is None:
            self._report(dev,transfer_id,'error','录音已过期，请重新按住桌宠说话')
            return
        threading.Thread(target=self._process,args=(dev,transfer_id,entry['pcm']),daemon=True).start()

    def _retire(self, dev_id: str, transfer_id: int) -> None:
        hist = self.retired.setdefault(dev_id, [])
        if transfer_id not in hist:
            hist.append(transfer_id)
            if len(hist) > 16:
                del hist[:-16]

    def on_packet(self, dev_id: str, packet: bytes) -> None:
        if len(packet) <= 20 or packet[:4] != b'MIC1':
            return
        transfer_id, offset, total, crc = struct.unpack('<IIII', packet[4:20])
        chunk = packet[20:]
        nbytes = len(chunk)
        completed_pcm = None
        error = None
        first = False

        with self.lock:
            now = time.monotonic()
            # Drop stale incomplete transfers (> 15s)
            cur = self.active.get(dev_id)
            if cur and (now - cur['updated']) > 15.0:
                self._retire(dev_id, cur['id'])
                self.active.pop(dev_id, None)
                cur = None

            if transfer_id in self.retired.get(dev_id, ()):
                return

            if total < MIN_MIC_PCM or total > MAX_MIC_PCM or total % 2 or offset % 2 or nbytes % 2 or nbytes > 8000 or offset + nbytes > total:
                error = 'invalid_mic_frame'
                self._retire(dev_id, transfer_id)
                if cur and cur['id'] == transfer_id:
                    self.active.pop(dev_id, None)
            else:
                if not cur or cur['id'] != transfer_id:
                    if cur:
                        self._retire(dev_id, cur['id'])
                    cur = {
                        'id': transfer_id,
                        'total': total,
                        'crc': crc,
                        'buf': bytearray(total),
                        'received': {},
                        'bytes': 0,
                        'updated': now,
                        'started': now,
                    }
                    self.active[dev_id] = cur
                    first = True

                if cur['total'] != total or cur['crc'] != crc:
                    error = 'conflicting_mic_header'
                    self._retire(dev_id, transfer_id)
                    self.active.pop(dev_id, None)
                else:
                    cur['updated'] = now
                    if offset in cur['received']:
                        if cur['received'][offset] != nbytes or cur['buf'][offset:offset + nbytes] != chunk:
                            error = 'conflicting_mic_chunk'
                    elif any(offset < start + length and start < offset + nbytes
                             for start, length in cur['received'].items()):
                        error = 'overlapping_mic_chunk'
                    else:
                        cur['buf'][offset:offset + nbytes] = chunk
                        cur['received'][offset] = nbytes
                        cur['bytes'] += nbytes
                    if error:
                        self._retire(dev_id, transfer_id)
                        self.active.pop(dev_id, None)
                    elif cur['bytes'] == total:
                        completed_pcm = bytes(cur['buf'])
                        upload_ms = round((now-cur['started'])*1000)
                        self._retire(dev_id, transfer_id)
                        self.active.pop(dev_id, None)

        if first and not error:self._report(dev_id,transfer_id,'receiving','正在接收桌宠录音')
        if error:
            print(f'[mic] {dev_id} id={transfer_id} error={error}', flush=True)
            self._report(dev_id, transfer_id, 'error', '录音数据异常，请重新按住桌宠说话')
            return

        if completed_pcm is not None:
            print(f'[mic-timing] voice-{transfer_id} upload_ms={upload_ms} audio_ms={len(completed_pcm)//32}', flush=True)
            if (zlib.crc32(completed_pcm) & 0xFFFFFFFF) != crc:
                print(f'[mic] {dev_id} id={transfer_id} crc mismatch', flush=True)
                self._report(dev_id, transfer_id, 'error', '录音传输不完整，请重新按住桌宠说话')
                return
            with self.lock:
                busy = dev_id in self.processing or len(self.processing)>=4
                if not busy:self.processing.add(dev_id)
            if busy:
                self._report(dev_id,transfer_id,'error','上一段录音仍在处理中，请稍后重新说')
                return
            threading.Thread(
                target=self._process,
                args=(dev_id, transfer_id, completed_pcm),
                daemon=True,
            ).start()

    def _process(self, dev_id: str, transfer_id: int, pcm: bytes) -> None:
        key=(dev_id,transfer_id)
        try:
            if pcm16_rms(pcm)<SILENCE_RMS_THRESHOLD:
                self._report(dev_id,transfer_id,'empty','声音太小，请靠近麦克风重新说')
                return
            self._report(dev_id,transfer_id,'transcribing','正在识别你说的话…')
            request_started=time.monotonic()
            busy_retries=0
            deadline=request_started+10
            while True:
                try:
                    text,asr_ms=transcribe(pcm)
                    break
                except urllib.error.HTTPError as exc:
                    if exc.code!=429 or time.monotonic()>=deadline:raise
                    busy_retries+=1
                    self._report(dev_id,transfer_id,'waiting','语音服务繁忙，正在等待…')
                    self.closed.wait(.5)
                    if self.closed.is_set():return
            print(f'[mic-timing] voice-{transfer_id} asr_request_ms={round((time.monotonic()-request_started)*1000)} asr_compute_ms={asr_ms} busy_retries={busy_retries}', flush=True)
            if not text:
                self._report(dev_id,transfer_id,'empty','没有听清，请重新按住桌宠说话')
                return
        except Exception as exc:
            print(f'[mic] {dev_id} id={transfer_id} ASR failed: {type(exc).__name__}',flush=True)
            with self.lock:
                self.failed[key]={'pcm':pcm,'expires':time.monotonic()+60}
                evicted=[]
                while len(self.failed)>4:
                    oldest=next(iter(self.failed));self.failed.pop(oldest);evicted.append(oldest)
            for dev,id in evicted:self._report(dev,id,'error','录音已释放，请重新按住桌宠说话')
            self._report(dev_id,transfer_id,'error','识别暂时失败，可在一分钟内重试',retryable=True)
            return
        finally:
            with self.lock:self.processing.discard(dev_id)
        # Successful recognition cannot be retried, even if a later AI call fails.
        self._report(dev_id,transfer_id,'done','已识别，正在回复')
        self.on_utterance(dev_id,transfer_id,text)
