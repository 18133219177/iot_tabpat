"""Bounded client for the persistent loopback CosyVoice service."""
import json
import os
import re
import urllib.request
import struct

MAX_PCM = 1440000
TONES = ('calm', 'happy', 'gentle')

def extract_tone(reply):
    tone, found = 'calm', False
    while match := re.match(r'^\s*\[tone:([^\]\r\n]*)\]\s*', reply, re.I):
        if not found:
            candidate = match.group(1).strip().lower()
            tone = candidate if candidate in TONES else 'calm'
        found = True
        reply = reply[match.end():]
    # Tone is selected once; discard any later metadata without changing it.
    reply = re.sub(r'\[tone:[^\]\r\n]*\]', '', reply, flags=re.I)
    return reply.strip() or '收到啦。', tone

def resolve_tone(tone, mode=None):
    mode = (mode if mode is not None else os.environ.get('TTS_STYLE', 'auto')).lower()
    return mode if mode in TONES else tone if tone in TONES else 'calm'

def synthesize(text, tone='calm'):
    if not isinstance(text, str) or not text.strip() or len(text) > 120:
        raise ValueError('本地语音文本长度必须为1到120字')
    payload = json.dumps({'text': text, 'tone': tone if tone in TONES else 'calm'}, ensure_ascii=False).encode('utf-8')
    request = urllib.request.Request('http://127.0.0.1:9880/synthesize', data=payload,
                                     headers={'Content-Type':'application/json'})
    with urllib.request.urlopen(request, timeout=120) as response:
        if response.headers.get('Content-Type','').split(';')[0] != 'application/octet-stream':
            raise ValueError('本地语音服务返回了非音频响应')
        size = int(response.headers.get('Content-Length', '0'))
        if not 0 < size <= MAX_PCM: raise ValueError('本地音频长度无效')
        pcm = response.read(MAX_PCM+1)
    if not pcm or len(pcm)%2 or len(pcm)>MAX_PCM or len(pcm)!=size:
        raise ValueError('本地语音音频格式或长度无效')
    return pcm


def stream_synthesize(text, tone='calm'):
    if not isinstance(text,str) or not text.strip() or len(text)>120:
        raise ValueError('本地语音文本长度必须为1到120字')
    payload=json.dumps({'text':text,'tone':tone if tone in TONES else 'calm'},ensure_ascii=False).encode('utf-8')
    req=urllib.request.Request('http://127.0.0.1:9880/stream',data=payload,headers={'Content-Type':'application/json'})
    def exact(response,size):
        parts=[]
        while size:
            data=response.read(size)
            if not data: raise ValueError('本地语音流未完整结束')
            parts.append(data); size-=len(data)
        return b''.join(parts)
    total=0
    with urllib.request.urlopen(req,timeout=30) as response:
        if response.headers.get('Content-Type')!='application/x-iotlab-pcm-stream':
            raise ValueError('本地语音流类型无效')
        while True:
            size=struct.unpack('<I',exact(response,4))[0]
            if size==0:
                if not total: raise ValueError('本地语音流为空')
                return
            if size%2 or size>MAX_PCM-total: raise ValueError('本地语音流超过上限或格式无效')
            data=exact(response,size); total+=size
            yield data
