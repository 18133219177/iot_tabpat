"""Doubao TTS 2.0 HTTP SSE, fixed PCM16/16k/mono output. No secret logging."""
import base64
import json
import os
import time
import urllib.error
import urllib.request
import uuid

ENDPOINT = 'https://openspeech.bytedance.com/api/v3/tts/unidirectional/sse'
DEFAULT_SPEAKER = 'zh_female_vv_uranus_bigtts'
MAX_PCM = 1440000


def response_lines(response, deadline):
    pending = bytearray()
    received = 0
    while True:
        if time.monotonic() > deadline:
            raise RuntimeError('豆包语音合成超时')
        # read1 performs at most one underlying read: slow trickle cannot hold readline forever.
        chunk = response.read1(8192)
        if time.monotonic() > deadline:
            raise RuntimeError('豆包语音合成超时')
        if not chunk:
            if pending: yield bytes(pending)
            return
        pending.extend(chunk)
        received += len(chunk)
        if len(pending) > 2 * MAX_PCM or received > 4 * MAX_PCM:
            raise RuntimeError('豆包返回的数据超过限制')
        while b'\n' in pending:
            line, _, rest = pending.partition(b'\n')
            pending = bytearray(rest)
            yield bytes(line)


def configured():
    return bool(os.environ.get('DOUBAO_TTS_API_KEY', '').strip())


def read_audio(response):
    chunks = []
    size = 0
    deadline = time.monotonic() + 20
    for index, raw in enumerate(response_lines(response, deadline)):
        if index >= 4096: raise RuntimeError('豆包返回过多事件')
        if time.monotonic() > deadline:
            raise RuntimeError('豆包语音合成超时')
        line = raw.decode('utf-8').strip()
        if not line.startswith('data:'):
            continue
        item = json.loads(line[5:].strip())
        if not isinstance(item, dict) or item.get('code') not in (0, 20000000):
            # Do not echo upstream error bodies which can contain request metadata.
            code = item.get('code', 'unknown') if isinstance(item, dict) else 'invalid'
            raise RuntimeError(f'豆包语音请求失败（{code}），请检查语音服务Key、音色权限和额度')
        if item.get('data'):
            chunk = base64.b64decode(item['data'], validate=True)
            size += len(chunk)
            if size > MAX_PCM:
                raise RuntimeError('单句音频超过45秒')
            chunks.append(chunk)
        if item['code'] == 20000000:
            if size == 0 or size % 2:
                raise RuntimeError('豆包返回的PCM音频为空或格式不完整')
            return b''.join(chunks)
    raise RuntimeError('豆包语音流提前结束，未播放不完整音频')


def synthesize(text):
    key = os.environ.get('DOUBAO_TTS_API_KEY', '').strip()
    if not key:
        raise RuntimeError('尚未配置 DOUBAO_TTS_API_KEY')
    headers = {
        'Content-Type': 'application/json',
        'Accept': 'text/event-stream',
        'X-Api-Key': key,
        'X-Api-Resource-Id': 'seed-tts-2.0',
        'X-Api-Request-Id': str(uuid.uuid4()),
    }
    body = {'user': {'uid': 'iotlab-gateway'}, 'req_params': {
        'text': text,
        'speaker': os.environ.get('DOUBAO_TTS_SPEAKER', DEFAULT_SPEAKER).strip() or DEFAULT_SPEAKER,
        'audio_params': {'format': 'pcm', 'sample_rate': 16000},
    }}
    request = urllib.request.Request(ENDPOINT, data=json.dumps(body, ensure_ascii=False).encode('utf-8'), headers=headers)
    try:
        with urllib.request.urlopen(request, timeout=8) as response:
            return read_audio(response)
    except urllib.error.HTTPError as exc:
        raise RuntimeError(f'豆包语音 HTTP {exc.code}，请检查语音服务Key、权限和额度') from None
    except (urllib.error.URLError, TimeoutError):
        raise RuntimeError('豆包语音网络连接失败或超时') from None
